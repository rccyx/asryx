#include "engine/transcription/rolling/quality.hpp"
#include "engine/transcription/rolling/reconcile.hpp"
#include "engine/transcription/rolling/rolling.hpp"

#include <algorithm>
#include <iostream>
#include <iterator>
#include <numeric>
#include <utility>

namespace engine::transcription::rolling {

namespace {
constexpr auto GUARD = RATE * 3 / 4;
constexpr auto REPLAY_MARGIN = 2 * RATE;
constexpr auto RECOVERY_WINDOW = 12 * RATE;
constexpr auto RECOVERY_OVERLAP = 2 * RATE;
} // namespace

using namespace recovery;

ryx::Result<Hypothesis, std::error_code>
Processor::_decode_once(std::span<const float> audio, Speech speech, DecodePurpose purpose)
{
  const auto prompt = purpose == DecodePurpose::primary && !speech.uncertain && !speech.weak
                          ? _build_prompt()
                          : std::vector<std::int32_t>{};
  auto decoded = _decode(audio, prompt, std::move(speech), purpose);
  if (decoded) {
    for (auto& word : decoded->words) {
      // Whisper's final timestamp is quantized and may extend slightly into
      // padding. Do not turn a wholly out-of-range word into valid evidence.
      if (word.begin < audio.size() && word.end > audio.size() && word.end - audio.size() <= GUARD)
      {
        word.end = audio.size();
      }
    }
  }
  return decoded;
}

ryx::Result<Words, std::error_code> Processor::_decode_words(std::span<const float> audio,
                                                             std::uint64_t base,
                                                             const Speech& speech,
                                                             DecodePurpose purpose)
{
  if (_prepare) {
    auto prompt = _prepare();
    if (!prompt) {
      return ryx::err(prompt.error());
    }
    _base_prompt = *std::move(prompt);
    _prepare = {};
  }
  // cancellation propagates. a failed inference is retried through the same
  // bounded cascade as an invalid hypothesis
  bool inference_failed = false;
  const auto attempt = [&](std::span<const float> part, const Speech& activity,
                           DecodePurpose mode) {
    return _decode_once(part, activity, mode).transform([&](Hypothesis decoded) {
      inference_failed = inference_failed || decoded.inference_failed;
      return std::move(decoded.words);
    });
  };
  auto decoded_primary = attempt(audio, speech, purpose);
  if (!decoded_primary) {
    return decoded_primary;
  }
  auto primary = *std::move(decoded_primary);
  const auto accept = [&](Words words) {
    _offset(words, base);
    return ryx::ok(std::move(words));
  };
  const auto quality = _quality(primary, speech, audio.size());
  if (!speech.uncertain && quality.valid()) {
    return accept(std::move(primary));
  }
  // Sensitive-only speech evidence does not justify a recovery cascade.
  // A valid first result is accepted above. All other audio remains retained.
  if (speech.weak) {
    if (inference_failed || vad::content_units(_text(primary)) != 0) {
      _mark_unresolved(base, base + audio.size());
    }
    return ryx::ok(Words{});
  }
  // Two negative detectors plus an empty lexical hypothesis are evidence of
  // likely silence, not a proof. The original PCM is retained regardless.
  if (speech.uncertain && !speech.detector_failed && !inference_failed && audio.size() < RATE &&
      _text(primary).empty())
  {
    return ryx::ok(Words{});
  }

  std::clog << "rolling: suspicious output at samples " << base << ".." << base + audio.size()
            << ", recovering without context\n";
  // If timestamps locate one small omission, repair that region first instead
  // of retranscribing the full window. The merged candidate must pass again.
  if (!speech.uncertain && quality.lexical && quality.gaps.size() == 1) {
    const auto& gap = quality.gaps.front();
    const auto begin = gap.begin > REPLAY_MARGIN ? gap.begin - REPLAY_MARGIN : 0;
    const auto end = std::min<std::uint64_t>(audio.size(), gap.end + REPLAY_MARGIN);
    if (end - begin <= RECOVERY_WINDOW && end - begin < audio.size()) {
      const auto activity = _clip_activity(speech, begin, end);
      const auto part = audio.subspan(begin, end - begin);
      auto local = attempt(part, activity, DecodePurpose::localized);
      if (!local) {
        return local;
      }
      if (!_valid(*local, activity, part.size())) {
        auto beam = attempt(part, activity, DecodePurpose::beam);
        if (!beam) {
          return beam;
        }
        local = std::move(beam);
      }
      if (_valid(*local, activity, part.size())) {
        _offset(*local, begin);
        auto repaired = reconcile(primary, *local, std::midpoint(gap.begin, gap.end), end);
        if (!repaired.unresolved && !repaired.unverified_extent &&
            _valid(repaired.words, speech, audio.size()))
        {
          return accept(std::move(repaired.words));
        }
      }
    }
  }
  // Seam, tail and localized decodes already use deterministic prompt-free
  // greedy inference. Repeating the same configuration cannot recover speech.
  Words independent;
  if (purpose == DecodePurpose::primary) {
    auto retry = attempt(audio, speech, DecodePurpose::independent);
    if (!retry) {
      return retry;
    }
    independent = *std::move(retry);
  }
  else {
    independent = primary;
  }
  if (speech.uncertain) {
    // Agreement between two decodes of the same model is not independent
    // acoustic evidence. Re-inspect a smaller acoustic region before trusting
    // text that contradicts both VAD passes. Otherwise preserve the WAV only.
    if (_valid(primary, speech, audio.size()) && _valid(independent, speech, audio.size()) &&
        _text(primary) == _text(independent))
    {
      const auto first = std::ranges::min_element(independent, {}, &Word::begin)->begin;
      const auto last = std::ranges::max_element(independent, {}, &Word::end)->end;
      const auto begin = first > RATE ? first - RATE : 0;
      const auto end = std::min<std::uint64_t>(audio.size(), last + RATE);
      if (end > begin && end - begin < audio.size()) {
        const auto part = audio.subspan(begin, end - begin);
        auto activity = _inspect(part);
        if (activity.end != 0 && !activity.uncertain) {
          auto local = attempt(part, activity, DecodePurpose::beam);
          if (!local) {
            return local;
          }
          if (_valid(*local, activity, part.size())) {
            _mark_unresolved(base, base + audio.size());
            _offset(*local, begin);
            return accept(*std::move(local));
          }
        }
      }
    }
    if (speech.detector_failed || inference_failed || vad::content_units(_text(primary)) != 0 ||
        vad::content_units(_text(independent)) != 0)
    {
      _mark_unresolved(base, base + audio.size());
    }
    return ryx::ok(Words{});
  }
  if (_valid(independent, speech, audio.size())) {
    return accept(std::move(independent));
  }

  // Recover small acoustic windows only after the cheap primary and context-free
  // attempts fail. Preserve overlap and reject unresolved reconciliation.
  if (audio.size() > RECOVERY_WINDOW) {
    Words recovered;
    std::uint64_t previous_end = 0;
    bool valid = true;
    bool previous_valid = false;
    for (std::uint64_t begin = 0; begin < audio.size();) {
      const auto end = std::min<std::uint64_t>(audio.size(), begin + RECOVERY_WINDOW);
      const auto part = audio.subspan(begin, end - begin);
      auto activity = _inspect(part);
      // A positive original interval cannot disappear merely because the
      // local VAD run missed it. Carry the original evidence into recovery.
      for (const auto& interval : speech.intervals) {
        const auto left = std::max(interval.begin, begin);
        const auto right = std::min(interval.end, end);
        if (right <= left) {
          continue;
        }
        activity.intervals.push_back({left - begin, right - begin});
      }
      std::ranges::sort(activity.intervals, {}, &vad::Interval::begin);
      std::vector<vad::Interval> combined;
      for (const auto& interval : activity.intervals) {
        if (!combined.empty() && interval.begin <= combined.back().end) {
          combined.back().end = std::max(combined.back().end, interval.end);
        }
        else {
          combined.push_back(interval);
        }
      }
      activity.intervals = std::move(combined);
      if (!activity.intervals.empty()) {
        activity.end = activity.intervals.back().end;
        activity.seconds = 0;
        activity.uncertain = false;
        for (const auto& interval : activity.intervals) {
          activity.seconds += static_cast<double>(interval.end - interval.begin) / RATE;
        }
      }
      bool current_valid = false;
      if (activity.end != 0 || activity.uncertain) {
        auto local = attempt(part, activity, DecodePurpose::localized);
        if (!local) {
          return local;
        }
        if (!_valid(*local, activity, part.size())) {
          auto beam = attempt(part, activity, DecodePurpose::beam);
          if (!beam) {
            return beam;
          }
          local = std::move(beam);
        }
        if (!_valid(*local, activity, part.size()) || activity.uncertain) {
          valid = false;
          _mark_unresolved(base + begin, base + end);
        }
        else {
          current_valid = true;
          _offset(*local, begin);
          if (!previous_valid || recovered.empty()) {
            // Keep earlier valid regions even if an intervening decode failed.
            recovered.insert(recovered.end(), std::make_move_iterator(local->begin()),
                             std::make_move_iterator(local->end()));
          }
          else {
            auto merged =
                reconcile(recovered, *local, std::midpoint(begin, previous_end), previous_end);
            if (merged.unresolved || merged.unverified_extent) {
              valid = false;
              _mark_unresolved(base + begin, base + previous_end, false);
              _ambiguous = _ambiguous || merged.unresolved;
              _unverified_extent = _unverified_extent || merged.unverified_extent;
            }
            recovered = std::move(merged.words);
          }
        }
      }
      previous_valid = current_valid;
      previous_end = end;
      if (end == audio.size()) {
        break;
      }
      begin = end - RECOVERY_OVERLAP;
    }
    if (valid && _valid(recovered, speech, audio.size())) {
      return accept(std::move(recovered));
    }
    if (!recovered.empty()) {
      if (valid) {
        _mark_unresolved(base, base + audio.size());
      }
      return accept(std::move(recovered));
    }
  }
  else {
    auto beam = attempt(audio, speech, DecodePurpose::beam);
    if (!beam) {
      return beam;
    }
    if (_valid(*beam, speech, audio.size())) {
      return accept(*std::move(beam));
    }
  }
  if (purpose != DecodePurpose::seam) {
    _mark_unresolved(base, base + audio.size());
  }
  return ryx::ok(Words{});
}

} // namespace engine::transcription::rolling

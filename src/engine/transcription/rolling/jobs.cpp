#include "engine/transcription/rolling/jobs.hpp"

#include "engine/transcription/rolling/quality.hpp"
#include "engine/transcription/rolling/reconcile.hpp"

#include <algorithm>
#include <iostream>
#include <iterator>
#include <numeric>
#include <utility>

namespace engine::transcription::rolling {
namespace {
using recovery::Words;
constexpr auto STEP = 2 * RATE;
constexpr auto PROBE = 3 * RATE;
constexpr auto PAUSE = 3 * RATE / 4;
constexpr unsigned MAX_ATTEMPTS = 8;
constexpr std::size_t MAX_PROMPT = 224;

bool _valid_candidate(Words& words, const Speech& speech, std::size_t size)
{
  for (auto& word : words) {
    if (word.begin < size && word.end > size && word.end - size <= PAUSE) {
      word.end = size;
    }
  }
  return recovery::_valid(words, speech, size);
}
} // namespace

Jobs::Jobs(Decode decode, Inspect inspect, Prepare prepare, ReadAudio read, SaveJob save,
           LoadJob load)
    : _decode(std::move(decode))
    , _inspect(std::move(inspect))
    , _prepare(std::move(prepare))
    , _read(std::move(read))
    , _save(std::move(save))
    , _load(std::move(load))
{
  _audio.reserve(LIMIT);
}

yx::Result<Words> Jobs::_infer(std::span<const float> audio, const Speech& speech,
                               DecodePurpose purpose)
{
  if (!_prepared) {
    if (_prepare) {
      YX_TRY(prompt, _prepare());
      _prompt = std::move(prompt);
    }
    _prepared = true;
  }
  std::vector<std::int32_t> prompt;
  if (purpose == DecodePurpose::primary || purpose == DecodePurpose::configured) {
    prompt = _prompt;
    if (purpose == DecodePurpose::primary) {
      prompt.insert(prompt.end(), _history.begin(), _history.end());
    }
  }
  auto result = _decode(audio, prompt, speech, purpose);
  if (!result && result.error().code == yx::ErrorCode::transcription) {
    std::clog << "rolling: inference failed: " << result.error().message << '\n';
    return yx::ok(Words{});
  }
  return result;
}

yx::Result<void> Jobs::_attempt(Job& job, std::span<const float> audio, const Speech& speech)
{
  ++job.attempt;
  if (job.attempt == 2 && _prompt.empty()) {
    ++job.attempt;
  }
  while (job.attempt >= 5 && job.attempt <= 7 &&
         audio.size() <= (job.attempt == 5   ? 15U
                          : job.attempt == 6 ? 10U
                                             : 7U) *
                             RATE)
  {
    ++job.attempt;
  }
  if (speech.end == 0 && !speech.uncertain && !speech.detector_failed) {
    if (job.attempt == 1) {
      job.state = CoverageState::likely_silence;
    }
    // A later VAD negative cannot invalidate earlier positive speech evidence.
    return yx::ok();
  }
  Words words;
  if (job.attempt <= 4 || job.attempt == 8) {
    const auto purpose = job.attempt == 1   ? DecodePurpose::primary
                         : job.attempt == 2 ? DecodePurpose::configured
                         : job.attempt == 3 ? DecodePurpose::independent
                         : job.attempt == 4 ? DecodePurpose::beam
                                            : DecodePurpose::beam_permissive;
    YX_TRY(candidate, _infer(audio, speech, purpose));
    words = std::move(candidate);
  }
  else {
    const auto width = (job.attempt == 5 ? 15U : job.attempt == 6 ? 10U : 7U) * RATE;
    const auto overlap = 2 * RATE;
    std::uint64_t previous_end = 0;
    bool valid = true;
    for (std::uint64_t begin = 0; begin < audio.size();) {
      const auto end = std::min<std::uint64_t>(audio.size(), begin + width);
      const auto part = audio.subspan(begin, end - begin);
      auto activity = recovery::_clip_activity(speech, begin, end);
      if (speech.uncertain && activity.end == 0) {
        YX_TRY(local, _inspect(part));
        activity = std::move(local);
      }
      if (activity.end != 0 || activity.uncertain) {
        YX_TRY(local, _infer(part, activity, DecodePurpose::localized));
        if (!_valid_candidate(local, activity, part.size())) {
          valid = false;
        }
        else {
          recovery::_offset(local, begin);
          auto merged = reconcile(words, local, std::midpoint(begin, previous_end), previous_end);
          valid = valid && !merged.unresolved && !merged.unverified_extent;
          words = std::move(merged.words);
        }
      }
      previous_end = end;
      if (end == audio.size()) {
        break;
      }
      begin = end - overlap;
    }
    if (!valid) {
      // Keep the valid regions for an explicitly incomplete final result.
      if (!speech.detector_failed && !speech.uncertain && words.size() > job.words.size()) {
        recovery::_offset(words, job.begin);
        job.words = std::move(words);
      }
      return yx::ok();
    }
  }
  if (_valid_candidate(words, speech, audio.size())) {
    // A detector failure gives no independent acoustic evidence. Keep the
    // text as a partial hypothesis rather than silently declaring success.
    if (!speech.uncertain && !speech.detector_failed) {
      job.state = CoverageState::recognized;
      recovery::_offset(words, job.begin);
      job.words = std::move(words);
    }
  }
  return yx::ok();
}

yx::Result<void> Jobs::_seal(const Speech& speech, bool final)
{
  Job job{.id = _count, .begin = _base, .end = _base + _audio.size(), .speech = speech};
  // Persist the outstanding job before inference. The WAV is already on disk.
  YX_TRY(_save(job));
  YX_TRY(_attempt(job, _audio, speech));
  YX_TRY(_save(job));
  ++_count;
  _last_end = job.end;
  _history.clear();
  if (job.state == CoverageState::recognized) {
    for (const auto& word : job.words) {
      _history.insert(_history.end(), word.tokens.begin(), word.tokens.end());
    }
    const auto budget = MAX_PROMPT - std::min(MAX_PROMPT, _prompt.size());
    if (_history.size() > budget) {
      _history.erase(_history.begin(), _history.end() - static_cast<std::ptrdiff_t>(budget));
    }
  }
  else if (job.state == CoverageState::unresolved && !speech.weak) {
    _retry.push_back(job.id);
  }
  const auto silence = _audio.size() - std::min<std::uint64_t>(speech.end, _audio.size());
  const auto overlap =
      !speech.uncertain && silence >= PAUSE ? std::min(OVERLAP, silence / 2) : OVERLAP;
  const auto advance = final ? _audio.size() : _audio.size() - overlap;
  _audio.erase(_audio.begin(), _audio.begin() + static_cast<std::ptrdiff_t>(advance));
  _base += advance;
  _next_check = TARGET;
  return yx::ok();
}

yx::Result<void> Jobs::append(std::span<const float> samples)
{
  if (_finished) {
    return yx::fail(yx::ErrorCode::transcription, "rolling queue already finished");
  }
  while (!samples.empty()) {
    const auto count = std::min(samples.size(), _next_check - _audio.size());
    _audio.insert(_audio.end(), samples.begin(),
                  samples.begin() + static_cast<std::ptrdiff_t>(count));
    samples = samples.subspan(count);
    if (_audio.size() != _next_check) {
      continue;
    }
    bool seal = _audio.size() == LIMIT;
    if (!seal) {
      YX_TRY(tail, _inspect(std::span<const float>(_audio).last(PROBE)));
      seal = !tail.uncertain && PROBE - std::min(PROBE, tail.end) >= PAUSE;
    }
    if (seal) {
      YX_TRY(speech, _inspect(_audio));
      seal = _audio.size() == LIMIT ||
             (!speech.uncertain &&
              _audio.size() - std::min<std::uint64_t>(speech.end, _audio.size()) >= PAUSE);
      if (seal) {
        YX_TRY(_seal(speech, false));
      }
    }
    if (!seal) {
      _next_check = std::min(LIMIT, _next_check + STEP);
    }
  }
  return yx::ok();
}

yx::Result<void> Jobs::recover_one()
{
  if (_retry.empty()) {
    return yx::ok();
  }
  const auto id = _retry.front();
  _retry.pop_front();
  YX_TRY(job, _load(id));
  YX_TRY(audio, _read(job.begin, job.end));
  if (audio.size() != job.end - job.begin) {
    return yx::fail(yx::ErrorCode::audio_read, "recovery PCM extent mismatch");
  }
  if (job.speech.detector_failed) {
    YX_TRY(observed, _inspect(audio));
    if (observed.end != 0 && !observed.detector_failed) {
      job.speech = std::move(observed);
    }
  }
  YX_TRY(_attempt(job, audio, job.speech));
  YX_TRY(_save(job));
  if (job.state == CoverageState::unresolved && job.attempt < MAX_ATTEMPTS) {
    _retry.push_back(id);
  }
  return yx::ok();
}

yx::Result<void> Jobs::seal_tail()
{
  if (_finished) {
    return yx::ok();
  }
  if (audio_end() > _last_end) {
    YX_TRY(speech, _inspect(_audio));
    YX_TRY(_seal(speech, true));
  }
  else {
    _base += _audio.size();
    _audio.clear();
  }
  _finished = true;
  return yx::ok();
}

} // namespace engine::transcription::rolling

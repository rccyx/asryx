#include "engine/transcription/rolling/jobs.hpp"
#include "engine/transcription/rolling/quality.hpp"
#include "platform/report.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <iterator>
#include <utility>

namespace engine::transcription::rolling {
namespace {

constexpr std::size_t BLOCK = 16UZ * 512UZ;
// quiet kept on both sides of a cut, so soft word edges stay in their window
constexpr std::uint64_t MARGIN = RATE * 15 / 100;

void _extend(std::vector<Range>& timeline, Range interval)
{
  if (!timeline.empty() && timeline.back().end + (RATE / 5) >= interval.begin) {
    timeline.back().end = std::max(timeline.back().end, interval.end);
    return;
  }
  timeline.push_back(interval);
}

void _normalize(Hypothesis& decoded, Range audio)
{
  const auto length = audio.end - audio.begin;
  if (!decoded.original.empty() && text_of(decoded.words) != decoded.original) {
    std::clog << "TokenTextMismatch: using original segment text\n";
    decoded.words = {
        {0, length, decoded.original, {}, false}
    };
  }
  std::uint64_t previous = 0;
  for (auto& word : decoded.words) {
    if (word.begin < previous || word.begin >= length || word.end < word.begin) {
      word.timed = false;
      word.begin = previous;
      word.end = length;
    }
    previous = word.begin;
    word.begin += audio.begin;
    word.end = audio.begin + std::min(word.end, length);
    if (!std::isfinite(word.confidence)) {
      word.confidence = 0;
    }
  }
}

} // namespace

Jobs::Jobs(Session session)
    : _session(std::move(session))
{
  _audio.reserve(TARGET);
}

void Jobs::_inspect(bool final)
{
  const auto unread = audio_end() - _inspected;
  const auto unit = _audio.size() == TARGET ? 512 : BLOCK;
  const auto size = final ? unread : unread - (unread % unit);
  if (size == 0) {
    return;
  }
  const auto samples = std::span<const float>(_audio).subspan(_inspected - _base, size);
  const auto observed = _session.inspect(samples);
  if (observed.uncertain || observed.detector_failed) {
    _extend(_unknown, {_inspected, _inspected + size});
    std::clog << "VadUnavailable samples=" << _inspected << ".." << _inspected + size << '\n';
  }
  for (const auto& interval : observed.intervals) {
    _extend(_speech, {_inspected + interval.begin, _inspected + interval.end});
  }
  _inspected += size;
}

std::optional<std::uint64_t> Jobs::_pause() const
{
  const auto earliest = _base + SHORTEST;
  if (_inspected < earliest || _activity({_base, _inspected}).uncertain) {
    return std::nullopt;
  }
  auto spoken = std::ranges::upper_bound(_speech, _base, {}, &Range::end);
  for (; spoken != _speech.end(); ++spoken) {
    const auto next = std::next(spoken);
    const auto resumes = next == _speech.end() ? _inspected : next->begin;
    const auto cut = std::max(earliest, spoken->end + MARGIN);
    if (cut + MARGIN <= resumes) {
      return cut;
    }
  }
  return std::nullopt;
}

void Jobs::_advance(std::uint64_t begin)
{
  _audio.erase(_audio.begin(), _audio.begin() + static_cast<std::ptrdiff_t>(begin - _base));
  _base = begin;
}

Speech Jobs::_activity(Range audio) const
{
  Speech speech{.end = 0, .seconds = 0};
  speech.uncertain = std::ranges::any_of(_unknown, [&](Range unknown) {
    return unknown.begin < audio.end && unknown.end > audio.begin;
  });
  for (const auto& interval : _speech) {
    if (interval.begin >= audio.end) {
      break;
    }
    if (interval.end <= audio.begin) {
      continue;
    }
    const auto begin = std::max(interval.begin, audio.begin) - audio.begin;
    speech.end = std::min(interval.end, audio.end) - audio.begin;
    speech.intervals.push_back({begin, speech.end});
    speech.seconds += static_cast<double>(speech.end - begin) / RATE;
  }
  return speech;
}

ryx::Result<Hypothesis, Fault> Jobs::_infer(DecodeInput input, std::size_t id) const
{
  const auto range = input.audio;
  std::clog << "decode job=" << id << " samples=" << range.begin << ".." << range.end
            << " seconds=" << static_cast<double>(range.begin) / RATE << ".."
            << static_cast<double>(range.end) / RATE << '\n'
            << std::flush;
  return _session.decode(input)
      .transform([&](Hypothesis decoded) {
        _normalize(decoded, range);
        return decoded;
      })
      .transform_error([&](std::error_code cause) {
        return Fault{.job = id,
                     .begin = range.begin,
                     .end = range.end,
                     .cause = cause,
                     .operation = "decode"};
      });
}

ryx::Result<void, Fault> Jobs::append(std::span<const float> samples)
{
  if (_finished) {
    return ryx::err(Fault{.job = count(),
                          .begin = _base,
                          .end = _base + samples.size(),
                          .cause = std::make_error_code(std::errc::invalid_argument),
                          .operation = "append after stop"});
  }
  while (!samples.empty()) {
    const auto taken = std::min({samples.size(), TARGET - _audio.size(), BLOCK});
    _audio.insert(_audio.end(), samples.begin(),
                  samples.begin() + static_cast<std::ptrdiff_t>(taken));
    samples = samples.subspan(taken);
    _inspect(false);
    const auto pause = _pause();
    if (!pause && _audio.size() != TARGET)
      continue;
    const auto end = pause.value_or(audio_end());
    if (auto sealed = _seal(end); !sealed) {
      return sealed;
    }
    _advance(pause ? end : end - OVERLAP);
  }
  return ryx::ok();
}

ryx::Result<void, Fault> Jobs::seal_tail()
{
  if (_finished) {
    return ryx::ok();
  }
  _inspect(true);
  if (audio_end() > (_jobs.empty() ? 0 : _jobs.back().end)) {
    if (auto tail = _seal(audio_end()); !tail) {
      return tail;
    }
  }
  _finished = true;
  return ryx::ok();
}

std::string describe(const Fault& fault)
{
  return std::string(fault.operation) + ", job " + std::to_string(fault.job) + ", samples " +
         std::to_string(fault.begin) + " to " + std::to_string(fault.end) + ": " +
         platform::describe(fault.cause);
}

} // namespace engine::transcription::rolling

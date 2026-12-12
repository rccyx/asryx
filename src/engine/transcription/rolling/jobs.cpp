#include "engine/transcription/rolling/jobs.hpp"

#include "engine/transcription/rolling/quality.hpp"
#include "engine/transcription/rolling/reconcile.hpp"
#include "platform/report.hpp"

#include <algorithm>
#include <numeric>
#include <system_error>
#include <utility>

namespace engine::transcription::rolling {
namespace {

// whole window decodes come first, each a different way of asking whisper
DecodePurpose _purpose(unsigned attempt)
{
  switch (attempt) {
    case 1:
      return DecodePurpose::primary;
    case 2:
      return DecodePurpose::configured;
    case 3:
      return DecodePurpose::independent;
    case 4:
      return DecodePurpose::beam;
    default:
      return DecodePurpose::beam_permissive;
  }
}

// localized attempts narrow the window each time, in samples
std::uint64_t _window(unsigned attempt)
{
  switch (attempt) {
    case 5:
      return std::uint64_t{15} * RATE;
    case 6:
      return std::uint64_t{10} * RATE;
    default:
      return std::uint64_t{7} * RATE;
  }
}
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

auto _fault_in(const Job& job)
{
  return [&job](std::error_code cause) {
    return Fault{.job = job.id, .begin = job.begin, .end = job.end, .cause = cause};
  };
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

ryx::Result<Words, std::error_code> Jobs::_infer(std::span<const float> audio, const Speech& speech,
                                                 DecodePurpose purpose)
{
  // the model loads on the first window that needs it
  if (!_prepared && _prepare) {
    auto prompt = _prepare();
    if (!prompt) {
      return ryx::err(prompt.error());
    }
    _prompt = *std::move(prompt);
  }
  _prepared = true;
  std::vector<std::int32_t> prompt;
  if (purpose == DecodePurpose::primary || purpose == DecodePurpose::configured) {
    prompt = _prompt;
    if (purpose == DecodePurpose::primary) {
      prompt.insert(prompt.end(), _history.begin(), _history.end());
    }
  }
  return _decode(audio, prompt, speech, purpose).transform([](Hypothesis decoded) {
    return std::move(decoded.words);
  });
}

ryx::Result<void, std::error_code> Jobs::_attempt(Job& job, std::span<const float> audio,
                                                  const Speech& speech)
{
  ++job.attempt;
  if (job.attempt == 2 && _prompt.empty()) {
    ++job.attempt;
  }
  while (job.attempt >= 5 && job.attempt <= 7 && audio.size() <= _window(job.attempt)) {
    ++job.attempt;
  }
  if (speech.end == 0 && !speech.uncertain && !speech.detector_failed) {
    if (job.attempt == 1) {
      job.state = CoverageState::likely_silence;
    }
    // A later VAD negative cannot invalidate earlier positive speech evidence.
    return ryx::ok();
  }
  Words words;
  if (job.attempt <= 4 || job.attempt == 8) {
    auto candidate = _infer(audio, speech, _purpose(job.attempt));
    if (!candidate) {
      return ryx::err(candidate.error());
    }
    words = *std::move(candidate);
  }
  else {
    const auto width = _window(job.attempt);
    const auto overlap = 2 * RATE;
    std::uint64_t previous_end = 0;
    bool valid = true;
    for (std::uint64_t begin = 0; begin < audio.size();) {
      const auto end = std::min<std::uint64_t>(audio.size(), begin + width);
      const auto part = audio.subspan(begin, end - begin);
      auto activity = recovery::_clip_activity(speech, begin, end);
      if (speech.uncertain && activity.end == 0) {
        activity = _inspect(part);
      }
      if (activity.end != 0 || activity.uncertain) {
        auto local = _infer(part, activity, DecodePurpose::localized);
        if (!local) {
          return ryx::err(local.error());
        }
        if (!_valid_candidate(*local, activity, part.size())) {
          valid = false;
        }
        else {
          recovery::_offset(*local, begin);
          auto merged = reconcile(words, *local, std::midpoint(begin, previous_end), previous_end);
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
      // keep the valid regions for an explicitly incomplete final result.
      if (!speech.detector_failed && !speech.uncertain && words.size() > job.words.size()) {
        recovery::_offset(words, job.begin);
        job.words = std::move(words);
      }
      return ryx::ok();
    }
  }
  if (_valid_candidate(words, speech, audio.size())) {
    // A detector failure gives no independent acoustic evidence
    if (!speech.uncertain && !speech.detector_failed) {
      job.state = CoverageState::recognized;
      recovery::_offset(words, job.begin);
      job.words = std::move(words);
    }
  }
  return ryx::ok();
}

ryx::Result<void, Fault> Jobs::_seal(const Speech& speech, bool final)
{
  Job job{.id = _count, .begin = _base, .end = _base + _audio.size(), .speech = speech};
  // the job is persisted before inference, so a crash mid decode still leaves it recoverable
  auto sealed = _save(job)
                    .and_then([&] { return _attempt(job, _audio, speech); })
                    .and_then([&] { return _save(job); })
                    .transform_error(_fault_in(job));
  if (!sealed) {
    return sealed;
  }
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
  return ryx::ok();
}

ryx::Result<void, Fault> Jobs::append(std::span<const float> samples)
{
  // once the tail is sealed the last job's end is final, so more audio has nowhere to go
  if (_finished) {
    return ryx::err(Fault{.job = _count,
                          .begin = _base,
                          .end = _base + samples.size(),
                          .cause = std::make_error_code(std::errc::invalid_argument)});
  }
  while (!samples.empty()) {
    const auto taken = std::min(samples.size(), _next_check - _audio.size());
    _audio.insert(_audio.end(), samples.begin(),
                  samples.begin() + static_cast<std::ptrdiff_t>(taken));
    samples = samples.subspan(taken);
    if (_audio.size() != _next_check) {
      continue;
    }
    bool seal = _audio.size() == LIMIT;
    if (!seal) {
      const auto tail = _inspect(std::span<const float>(_audio).last(PROBE));
      seal = !tail.uncertain && PROBE - std::min(PROBE, tail.end) >= PAUSE;
    }
    if (seal) {
      const auto speech = _inspect(_audio);
      seal = _audio.size() == LIMIT ||
             (!speech.uncertain &&
              _audio.size() - std::min<std::uint64_t>(speech.end, _audio.size()) >= PAUSE);
      if (seal) {
        if (auto sealed = _seal(speech, false); !sealed) {
          return sealed;
        }
      }
    }
    if (!seal) {
      _next_check = std::min(LIMIT, _next_check + STEP);
    }
  }
  return ryx::ok();
}

ryx::Result<void, Fault> Jobs::recover_one()
{
  if (_retry.empty()) {
    return ryx::ok();
  }
  const auto id = _retry.front();
  auto retry =
      _load(id)
          .transform_error([id](std::error_code cause) {
            return Fault{.job = id, .begin = 0, .end = 0, .cause = cause};
          })
          .and_then([this](Job job) {
            return _read(job.begin, job.end)
                .and_then([&](std::vector<float> audio) -> ryx::Result<void, std::error_code> {
                  // a short read means the WAV lost samples this job was sealed over
                  if (audio.size() != job.end - job.begin) {
                    return ryx::err(std::make_error_code(std::errc::bad_message));
                  }
                  if (job.speech.detector_failed) {
                    auto observed = _inspect(audio);
                    if (observed.end != 0 && !observed.detector_failed) {
                      job.speech = std::move(observed);
                    }
                  }
                  return _attempt(job, audio, job.speech);
                })
                .and_then([&] { return _save(job); })
                .transform([&] {
                  return job.state == CoverageState::unresolved && job.attempt < MAX_ATTEMPTS;
                })
                .transform_error(_fault_in(job));
          });
  return retry.transform([this, id](bool again) {
    _retry.pop_front();
    if (again) {
      _retry.push_back(id);
    }
  });
}

ryx::Result<void, Fault> Jobs::seal_tail()
{
  if (_finished) {
    return ryx::ok();
  }
  if (audio_end() > _last_end) {
    if (auto sealed = _seal(_inspect(_audio), true); !sealed) {
      return sealed;
    }
  }
  else {
    _base += _audio.size();
    _audio.clear();
  }
  _finished = true;
  return ryx::ok();
}

std::string describe(const Fault& fault)
{
  return "job " + std::to_string(fault.job) + ", samples " + std::to_string(fault.begin) + " to " +
         std::to_string(fault.end) + ": " + platform::describe(fault.cause);
}

} // namespace engine::transcription::rolling

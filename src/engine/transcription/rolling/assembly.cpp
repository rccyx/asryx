#include "engine/transcription/rolling/jobs.hpp"
#include "engine/transcription/rolling/quality.hpp"

#include <algorithm>
#include <iostream>
#include <ryx/ryx.hpp>
#include <sstream>

namespace engine::transcription::rolling {

std::string Jobs::transcript() const
{
  std::string text;
  for (const auto& job : _jobs) {
    const auto& join = _joins[job.id];
    const auto trim = job.id + 1 < count() ? _joins[job.id + 1].trim_left : 0;
    text += text_of(join.retained_bridge);
    text += text_of(join.bridge);
    const auto words = std::span<const Word>(job.words);
    if (join.skip_right > words.size() || trim > words.size() - join.skip_right) {
      text += text_of(words);
      continue;
    }
    text += text_of(words.subspan(join.skip_right, words.size() - trim - join.skip_right));
  }
  if (!_unlocalized_batch.empty()) {
    text += "\n" + _unlocalized_batch;
  }
  return text;
}

bool Jobs::review_only() const
{
  return _speech.empty() || std::ranges::any_of(_issues, [](const Issue& issue) {
           return !issue.resolved && (issue.reason == "sparse" || issue.reason == "repetition" ||
                                      issue.reason == "vad_disagreement");
         });
}

std::string Jobs::unresolved() const
{
  std::ostringstream rows;
  for (const auto& issue : _issues) {
    if (!issue.resolved) {
      rows << issue.target.begin << '\t' << issue.target.end << '\t' << issue.reason << '\t'
           << issue.job << '\t' << issue.attempts << '\n';
    }
  }
  return rows.str();
}

bool Jobs::_needs_fallback() const
{
  // isolated sub second VAD hits still get all their local retries and a warning, so avoid
  // reprocessing hours of audio for a single short hit
  double missing = 0;
  bool failed = false;
  for (const auto& issue : _issues) {
    if (issue.recoverable()) {
      missing += _activity(issue.target).seconds;
      failed |= issue.reason == "whisper_failed";
    }
  }
  const bool fallback = failed || missing >= 1.0;
  std::clog << "unresolved speech_seconds=" << missing << " fallback=" << fallback << '\n';
  return fallback;
}

ryx::Result<bool, Fault> Jobs::assemble(const Emit& emit)
{
  if (!_finished || pending()) {
    return ryx::err(Fault{.job = count(),
                          .begin = _base,
                          .end = audio_end(),
                          .cause = std::make_error_code(std::errc::operation_in_progress),
                          .operation = "assemble"});
  }
  const bool fallback = _needs_fallback();
  const auto publish = [&] {
    const auto open = unresolved();
    std::clog << "final samples=" << audio_end() << " jobs=" << count() << " fallback=" << fallback
              << " complete=" << open.empty() << '\n'
              << open << std::flush;
    return emit(transcript())
        .transform([&] { return open.empty(); })
        .transform_error([&](std::error_code cause) {
          return Fault{.job = count(),
                       .begin = 0,
                       .end = audio_end(),
                       .cause = cause,
                       .operation = "publish transcript"};
        });
  };
  if (!fallback)
    return publish();

  return ryx::run<"BatchFailed">([&] { return _fallback(); })
      .match([]() -> ryx::Result<void, Fault> { return ryx::ok(); },
             ryx::on<"BatchFailed">([](const auto& failure) -> ryx::Result<void, Fault> {
               const auto& fault = failure.cause;
               if (fault.cause == std::errc::operation_canceled || fault.operation == "save chunk")
                 return ryx::err(fault);
               std::clog << failure.tag() << " " << describe(fault) << '\n';
               return ryx::ok();
             }))
      .and_then([&] {
        ryx::Result<void, Fault> repaired = ryx::ok();
        while (repaired && pending())
          repaired = recover_one();
        return repaired;
      })
      .and_then(publish);
}

} // namespace engine::transcription::rolling

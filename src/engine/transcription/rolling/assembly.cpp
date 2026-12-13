#include "engine/transcription/rolling/jobs.hpp"
#include "engine/transcription/rolling/quality.hpp"
#include "platform/report.hpp"

#include <algorithm>
#include <iostream>
#include <sstream>

namespace engine::transcription::rolling {

std::string Jobs::transcript() const
{
  std::string text;
  for (const auto& job : _jobs) {
    const auto& join = _joins[job.id];
    const auto trim = job.id + 1 < count() ? _joins[job.id + 1].trim_left : 0;
    text += text_of(join.bridge);
    const auto words = std::span<const Word>(job.words);
    text += text_of(words.subspan(join.skip_right, words.size() - trim - join.skip_right));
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

ryx::Result<bool, Fault> Jobs::assemble(const Emit& emit)
{
  if (!_finished || pending()) {
    return ryx::err(Fault{count(), _base, audio_end(),
                          std::make_error_code(std::errc::operation_in_progress), "assemble"});
  }
  // Isolated sub-second VAD hits still get all their local retries and a
  // warning. Avoid reprocessing hours of audio for a single short hit.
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
  if (fallback) {
    auto batch = _fallback();
    if (!batch) {
      if (batch.error().cause == std::errc::operation_canceled ||
          batch.error().operation == "save chunk")
      {
        return ryx::err(batch.error());
      }
      std::clog << "BatchFailed " << describe(batch.error()) << '\n';
    }
    while (pending()) {
      if (auto repair = recover_one(); !repair) {
        return ryx::err(repair.error());
      }
    }
  }
  const auto open = unresolved();
  std::clog << "final samples=" << audio_end() << " jobs=" << count() << " fallback=" << fallback
            << " complete=" << open.empty() << '\n'
            << open << std::flush;
  return emit(transcript())
      .transform([&] { return open.empty(); })
      .transform_error([&](std::error_code cause) {
        return Fault{count(), 0, audio_end(), cause, "publish transcript"};
      });
}

} // namespace engine::transcription::rolling

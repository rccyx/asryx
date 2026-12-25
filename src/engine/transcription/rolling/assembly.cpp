#include "engine/transcription/rolling/jobs.hpp"
#include "engine/transcription/rolling/quality.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace engine::transcription::rolling {

std::string Jobs::transcript() const
{
  std::string text;
  for (const auto& job : _jobs) {
    const auto words = std::span<const Word>(job.words);
    const auto skip = _joins[job.id].skip_right;
    const auto drop = job.id + 1 < count() ? _joins[job.id + 1].drop_left : 0;
    const auto kept = words.size() - std::min(words.size(), skip + drop);
    const auto part = text_of(words.subspan(skip, kept));
    if (!text.empty() && !part.empty() && !std::isspace(static_cast<unsigned char>(text.back())) &&
        !std::isspace(static_cast<unsigned char>(part.front())))
    {
      text += ' ';
    }
    text += part;
  }
  return text;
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
    return ryx::err(Fault{.job = count(),
                          .begin = _base,
                          .end = audio_end(),
                          .cause = std::make_error_code(std::errc::operation_in_progress),
                          .operation = "assemble"});
  }
  return emit(transcript())
      .transform([&] { return unresolved().empty(); })
      .transform_error([&](std::error_code cause) {
        return Fault{.job = count(),
                     .begin = 0,
                     .end = audio_end(),
                     .cause = cause,
                     .operation = "publish transcript"};
      });
}

} // namespace engine::transcription::rolling

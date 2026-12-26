#include "platform/report.hpp"
#include "runtime/session/session.hpp"
#include "runtime/stream/stream.hpp"
#include "runtime/transcription/transcription.hpp"

#include <string>
#include <utility>

namespace runtime::stream {

namespace {

std::string _save(const std::filesystem::path& file, engine::Transcript& transcript)
{
  auto text = session::trim(std::move(transcript.text));
  if (text.empty())
    return "batch transcription produced no text";
  const auto existing = platform::read_file(file);
  if (!existing && existing.error() != std::errc::no_such_file_or_directory) {
    return "couldn't read the rolling transcript before recovery: " +
           platform::describe(existing.error());
  }
  const auto prefix = existing ? session::trim(*existing) : std::string{};
  if (!prefix.empty() && !text.contains(prefix))
    text = prefix + "\n" + text;
  if (auto saved = platform::replace_file(file, text); !saved)
    return "couldn't publish batch recovery: " + platform::describe(saved.error());
  return transcript.reliable ? "batch recovery completed" : "batch recovery needs review";
}

} // namespace

std::string recover_failed_worker(const std::filesystem::path& dir)
{
  const auto failed = [](const auto& failure) {
    return "batch recovery failed, " + platform::render(failure);
  };
  return transcription::transcribe_session(dir).match(
      [&dir](engine::Transcript& transcript) {
        return session::cancel_requested(dir) ? std::string{}
                                              : _save(dir / "transcript.txt", transcript);
      },
      ryx::on<"ConfigUnreadable">(failed), ryx::on<"ModelNotInstalled">(failed),
      ryx::on<"VadModelMissing">(failed), ryx::on<"RecordingUntranscribable">(failed));
}

} // namespace runtime::stream

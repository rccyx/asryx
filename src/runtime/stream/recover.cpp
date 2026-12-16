#include "config/config.hpp"
#include "platform/report.hpp"
#include "runtime/session/session.hpp"
#include "runtime/stream/stream.hpp"
#include "runtime/transcription/transcription.hpp"

#include <string>
#include <utility>

namespace runtime::stream {

std::string recover_failed_worker(const std::filesystem::path& dir)
{
  const auto file = dir / "transcript.txt";
  const auto existing = platform::read_file(file);
  if (!existing && existing.error() != std::errc::no_such_file_or_directory) {
    return "couldn't read the rolling transcript before recovery: " +
           platform::describe(existing.error());
  }
  auto cfg = config::load_session(dir);
  if (!cfg)
    return "batch config: " + platform::describe(cfg.error());
  if (session::cancel_requested(dir))
    return {};
  auto batch = transcription::plan_batch(dir, *cfg);
  if (!batch)
    return "batch model unavailable: " + batch.error();
  auto planned = transcription::plan_vad(*batch);
  if (!planned)
    return "batch VAD unavailable: " + planned.error().string();
  auto decoded = transcription::transcribe(*planned);
  if (!decoded)
    return "batch transcription failed: " + platform::describe(decoded.error());
  if (session::cancel_requested(dir))
    return {};
  auto text = session::trim(std::move(decoded->text));
  if (text.empty())
    return "batch transcription produced no text";
  const auto prefix = existing ? session::trim(*existing) : std::string{};
  if (!prefix.empty() && !text.contains(prefix))
    text = prefix + "\n" + text;
  if (auto saved = platform::replace_file(file, text); !saved)
    return "couldn't publish batch recovery: " + platform::describe(saved.error());
  return decoded->reliable ? "batch recovery completed" : "batch recovery needs review";
}

} // namespace runtime::stream

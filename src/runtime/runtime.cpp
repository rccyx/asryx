#include "runtime/runtime.hpp"

#include "constants/constants.hpp"
#include "engine/engine.hpp"
#include "platform/fs.hpp"
#include "runtime/recording/recording.hpp"
#include "runtime/session/session.hpp"
#include "runtime/stream/stream.hpp"
#include "runtime/transcription/transcription.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace runtime {

namespace {

std::string _notification_for(const yx::Error& error)
{
  if (error.message.find("invalid wav") != std::string::npos ||
      error.message.find("unsupported wav") != std::string::npos)
  {
    return std::string(constants::notifications::audio_parse_failed);
  }

  if (error.message.find("wav file") != std::string::npos ||
      error.message.find("audio file") != std::string::npos)
  {
    return std::string(constants::notifications::audio_read_failed);
  }

  if (error.message.find("recorder") != std::string::npos) {
    return std::string(constants::notifications::recorder_failed);
  }

  if (error.message.find("clipboard") != std::string::npos) {
    return std::string(constants::notifications::clipboard_failed);
  }

  if (error.message.find("pipe") != std::string::npos ||
      error.message.find("process stdin") != std::string::npos)
  {
    return std::string(constants::notifications::pipe_target_failed);
  }

  if (error.message.find("transcription") != std::string::npos ||
      error.message.find("whisper") != std::string::npos ||
      error.message.find("VAD") != std::string::npos)
  {
    return std::string(constants::notifications::transcription_failed);
  }

  return std::string(constants::notifications::runtime_failed);
}

void _handle_runtime_error(const std::filesystem::path& runtime_dir, const yx::Error& error)
{
  const auto recorder_error = session::recorder_error_text(runtime_dir);

  std::ostringstream content;
  content << "error: " << error.message << "\n";
  if (!recorder_error.empty()) {
    content << recorder_error << "\n";
  }

  if (stream::active(runtime_dir)) {
    // A failed rolling session must never silently discard the sole audio copy.
    std::ifstream worker_log(runtime_dir / "stream.err");
    std::string line;
    while (std::getline(worker_log, line)) {
      content << line << '\n';
    }
    if (!std::filesystem::exists(runtime_dir / "stream.finish")) {
      const auto recorder = stream::live_recorder_pid(runtime_dir);
      if (recorder) {
        const auto stopped = engine::stop_recording(*recorder);
        if (!stopped || !*stopped) {
          yx::ignore_failure(session::write_log(
              runtime_dir, content.str() + "\nrecorder still running; session retained\n"));
          yx::ignore_failure(engine::send_notification(_notification_for(error)));
          yx::ignore_failure(session::release_lock(runtime_dir));
          return;
        }
      }
    }
    const auto stopped = stream::cancel_worker(runtime_dir);
    if (!stopped) {
      content << "\n" << stopped.error().message;
    }
    const auto source = session::recorder_wav_path(runtime_dir);
    if (std::filesystem::exists(source)) {
      const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
      const auto saved = runtime_dir / ("failed-" + std::to_string(stamp) + ".wav");
      std::error_code ec;
      std::filesystem::rename(source, saved, ec);
      if (ec) {
        yx::ignore_failure(session::write_log(
            runtime_dir, content.str() + "\nfailed to preserve recording: " + ec.message() + "\n"));
        yx::ignore_failure(engine::send_notification(_notification_for(error)));
        yx::ignore_failure(session::release_lock(runtime_dir));
        return;
      }
      content << "\nrecording retained: " << saved.string() << "\n";
    }
  }
  yx::ignore_failure(session::write_log(runtime_dir, content.str()));
  yx::ignore_failure(engine::send_notification(_notification_for(error)));
  yx::ignore_failure(session::clean_payload(runtime_dir));
  yx::ignore_failure(session::release_lock(runtime_dir));
}

yx::Result<bool> _cancel_recording(const std::filesystem::path& runtime_dir)
{
  const auto acquired = session::acquire_lock(runtime_dir);
  if (!acquired) {
    return std::unexpected(acquired.error());
  }

  if (!*acquired) {
    return yx::ok(false);
  }

  const bool rolling = stream::active(runtime_dir);
  const auto rec_pid =
      rolling ? stream::live_recorder_pid(runtime_dir) : session::live_recorder_pid(runtime_dir);
  if (!rec_pid && !rolling) {
    yx::ignore_failure(session::release_lock(runtime_dir));
    return yx::ok(true);
  }

  if (rolling) {
    const auto marker = session::create_cancel_marker(runtime_dir);
    if (!marker) {
      yx::ignore_failure(session::release_lock(runtime_dir));
      return std::unexpected(marker.error());
    }
  }

  if (rec_pid) {
    const auto stopped = engine::stop_recording(*rec_pid);
    if (!stopped) {
      yx::ignore_failure(session::release_lock(runtime_dir));
      return std::unexpected(stopped.error());
    }
    if (!*stopped) {
      yx::ignore_failure(session::release_lock(runtime_dir));
      return yx::fail(yx::ErrorCode::recorder, "recorder didn't stop!");
    }
  }

  const auto cleaned = session::clean_payload(runtime_dir);
  if (!cleaned) {
    yx::ignore_failure(session::release_lock(runtime_dir));
    return std::unexpected(cleaned.error());
  }

  yx::ignore_failure(engine::send_notification(std::string(constants::notifications::cancelled)));
  const auto released = session::release_lock(runtime_dir);
  if (!released) {
    return std::unexpected(released.error());
  }

  return yx::ok(true);
}

yx::Result<void> _cancel_transcribing(const std::filesystem::path& runtime_dir)
{
  const auto marker = session::create_cancel_marker(runtime_dir);
  if (!marker) {
    return std::unexpected(marker.error());
  }

  if (!*marker) {
    return yx::ok();
  }

  if (session::wait_for_idle(runtime_dir)) {
    return yx::ok();
  }

  if (session::status_for(runtime_dir) == constants::runtime::transcribing_state) {
    yx::ignore_failure(
        engine::send_notification(std::string(constants::notifications::cancelling)));
  }

  return yx::ok();
}

yx::Result<void> _toggle_recording(const std::filesystem::path& runtime_dir)
{
  if (stream::active(runtime_dir)) {
    return stream::stop_and_deliver(runtime_dir);
  }
  const auto rec_pid = session::live_recorder_pid(runtime_dir);
  if (!rec_pid) {
    return recording::start(runtime_dir);
  }
  return transcription::stop_and_transcribe(runtime_dir, *rec_pid);
}

} // namespace

yx::Result<std::string> get_status()
{
  return yx::ok(session::status_for(platform::get_runtime_directory()));
}

yx::Result<void> cancel()
{
  const auto runtime_dir = platform::get_runtime_directory();
  const auto status = session::status_for(runtime_dir);
  yx::Result<void> result = yx::ok();

  if (status == constants::runtime::idle_state) {
    return yx::ok();
  }

  if (status == constants::runtime::recording_state) {
    const auto cancelled = _cancel_recording(runtime_dir);
    if (!cancelled) {
      _handle_runtime_error(runtime_dir, cancelled.error());
      return std::unexpected(cancelled.error());
    }

    if (*cancelled) {
      return yx::ok();
    }

    if (session::status_for(runtime_dir) == constants::runtime::transcribing_state) {
      result = _cancel_transcribing(runtime_dir);
      if (!result) {
        _handle_runtime_error(runtime_dir, result.error());
      }

      return result;
    }

    return yx::ok();
  }

  if (status == constants::runtime::transcribing_state) {
    result = _cancel_transcribing(runtime_dir);
    if (!result) {
      _handle_runtime_error(runtime_dir, result.error());
    }

    return result;
  }

  return yx::ok();
}

yx::Result<void> toggle()
{
  const auto runtime_dir = platform::get_runtime_directory();
  const auto acquired = session::acquire_lock(runtime_dir);
  if (!acquired) {
    return std::unexpected(acquired.error());
  }

  if (!*acquired) {
    return yx::ok();
  }

  const auto result = _toggle_recording(runtime_dir);
  if (!result) {
    _handle_runtime_error(runtime_dir, result.error());
    return std::unexpected(result.error());
  }

  const auto released = session::release_lock(runtime_dir);
  if (!released) {
    _handle_runtime_error(runtime_dir, released.error());
    return std::unexpected(released.error());
  }

  return yx::ok();
}

yx::Result<int> run_rolling_worker()
{
  return stream::run_worker();
}

} // namespace runtime

#include "runtime/runtime.hpp"

#include "constants/constants.hpp"
#include "engine/engine.hpp"
#include "platform/fs.hpp"
#include "runtime/recording/recording.hpp"
#include "runtime/session/session.hpp"
#include "runtime/session/storage.hpp"
#include "runtime/stream/stream.hpp"
#include "runtime/transcription/transcription.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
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

  if (std::filesystem::exists(runtime_dir)) {
    std::ifstream worker_log(runtime_dir / "stream.err");
    std::string line;
    while (std::getline(worker_log, line)) {
      content << line << '\n';
    }
    if (session::current_boot(runtime_dir) &&
        !std::filesystem::exists(runtime_dir / "stream.finish"))
    {
      const auto recorder = stream::live_recorder_pid(runtime_dir);
      if (recorder) {
        const auto stopped = engine::stop_recording(*recorder);
        if (!stopped || !*stopped) {
          yx::ignore_failure(session::write_log(
              runtime_dir, content.str() + "\nrecorder still running (recording preserved)\n"));
          yx::ignore_failure(engine::send_notification(_notification_for(error)));
          yx::ignore_failure(session::release_lock(runtime_dir));
          return;
        }
      }
    }
    const auto stopped = stream::cancel_worker(runtime_dir);
    if (stopped) {
      yx::ignore_failure(session::write_log(runtime_dir, content.str()));
      const auto archive = session::retain(runtime_dir);
      if (archive) {
        std::cerr << "session retained: " << archive->string() << '\n';
      }
      else {
        std::cerr << archive.error().message << "\nsession retained: " << runtime_dir << '\n';
      }
    }
    else {
      yx::ignore_failure(session::write_log(runtime_dir, content.str() + stopped.error().message));
      std::cerr << "session retained: " << runtime_dir << '\n';
    }
  }
  yx::ignore_failure(engine::send_notification(_notification_for(error)));
  yx::ignore_failure(session::release_lock(runtime_dir));
}

yx::Result<bool> _cancel_recording(const std::filesystem::path& runtime_dir)
{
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
      return std::unexpected(marker.error());
    }
  }

  if (rec_pid) {
    const auto stopped = engine::stop_recording(*rec_pid);
    if (!stopped) {
      return std::unexpected(stopped.error());
    }
    if (!*stopped) {
      return yx::fail(yx::ErrorCode::recorder, "recorder didn't stop!");
    }
  }

  const auto cleaned = session::clean_payload(runtime_dir);
  if (!cleaned) {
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
  const auto rec_pid =
      session::current_boot(runtime_dir) ? session::live_recorder_pid(runtime_dir) : std::nullopt;
  if (!rec_pid) {
    return recording::start(runtime_dir);
  }
  return transcription::stop_and_transcribe(runtime_dir, *rec_pid);
}

} // namespace

yx::Result<std::string> get_status()
{
  const auto dir = platform::get_runtime_directory();
  if (dir.empty()) {
    return yx::fail(yx::ErrorCode::filesystem, "HOME environment variable not set");
  }
  return yx::ok(session::status_for(dir));
}

yx::Result<void> cancel()
{
  const auto runtime_dir = platform::get_runtime_directory();
  if (runtime_dir.empty()) {
    return yx::fail(yx::ErrorCode::filesystem, "HOME environment variable not set");
  }
  const auto status = session::status_for(runtime_dir);
  yx::Result<void> result = yx::ok();

  if (status == constants::runtime::idle_state) {
    return yx::ok();
  }

  if (status == constants::runtime::recording_state) {
    const auto acquired = session::acquire_lock(runtime_dir);
    if (!acquired) {
      return std::unexpected(acquired.error());
    }
    if (*acquired) {
      const auto cancelled = _cancel_recording(runtime_dir);
      if (!cancelled) {
        _handle_runtime_error(runtime_dir, cancelled.error());
        return std::unexpected(cancelled.error());
      }
      return yx::ok();
    }

    if (session::status_for(runtime_dir) == constants::runtime::transcribing_state) {
      result = _cancel_transcribing(runtime_dir);

      return result;
    }

    return yx::ok();
  }

  if (status == constants::runtime::transcribing_state) {
    result = _cancel_transcribing(runtime_dir);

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

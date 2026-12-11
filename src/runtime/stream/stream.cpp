#include "runtime/stream/stream.hpp"

#include "config/config.hpp"
#include "constants/constants.hpp"
#include "engine/engine.hpp"
#include "engine/transcription/vad/speech.hpp"
#include "platform/fs.hpp"
#include "platform/process.hpp"
#include "runtime/session/session.hpp"
#include "runtime/session/storage.hpp"
#include "runtime/stream/worker.hpp"
#include "runtime/transcription/transcription.hpp"

#include <chrono>
#include <csignal>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <thread>

namespace runtime::stream {

namespace {
using Path = std::filesystem::path;

std::optional<pid_t> _worker_pid(const Path& dir)
{
  std::ifstream in(dir / "stream.pid");
  std::string line;
  std::getline(in, line);
  std::istringstream record(line);
  return platform::read_live_process(record);
}

yx::Result<void> _write_text(const Path& file, const std::string& text)
{
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  if (!out || !(out << text) || !out.flush()) {
    return yx::fail(yx::ErrorCode::filesystem,
                    "cannot write rolling session file: " + file.string());
  }
  out.close();
  return out ? yx::ok()
             : yx::Result<void>(
                   yx::fail(yx::ErrorCode::filesystem, "cannot close rolling session file"));
}

yx::Result<void> _await_worker(const Path& dir)
{
  const auto pid = _worker_pid(dir);
  while (!std::filesystem::exists(dir / "stream.done") &&
         !std::filesystem::exists(dir / "stream.failed"))
  {
    if (session::cancel_requested(dir) || !pid || _worker_pid(dir) != pid) {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  // Stop before cleanup can remove files still used by the worker.
  return cancel_worker(dir);
}

yx::Result<void> _deliver(const Path& dir)
{
  if (session::cancel_requested(dir)) {
    return session::clean_payload(dir);
  }
  if (!std::filesystem::exists(dir / "stream.done")) {
    std::ifstream failure(dir / "stream.failed");
    std::string message;
    std::getline(failure, message);
    return yx::fail(yx::ErrorCode::transcription,
                    "rolling transcription failed: " +
                        (message.empty() ? "worker exited without a transcript" : message));
  }
  std::ifstream in(dir / "transcript.txt", std::ios::binary);
  if (!in) {
    return yx::fail(yx::ErrorCode::transcription, "cannot read rolling transcript");
  }
  const std::string output((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (in.bad()) {
    return yx::fail(yx::ErrorCode::transcription, "cannot read rolling transcript");
  }
  const auto trimmed = session::trim(output);
  const bool interrupted = std::filesystem::exists(dir / "stream.interrupted") ||
                           std::filesystem::exists(dir / "stream.warning");
  if (interrupted) {
    std::ifstream warnings(dir / "stream.warning");
    std::string warning;
    std::getline(warnings, warning);
    if (std::filesystem::exists(dir / "stream.interrupted")) {
      warning = warning.empty() ? "recorder exited before stop"
                                : "recorder exited before stop. " + warning;
    }
    YX_TRY(
        session::write_log(dir, "warning: " + warning + "\n" + session::recorder_error_text(dir)));
  }
  if (!trimmed.empty() && engine::transcription::vad::content_units(trimmed) == 0) {
    YX_TRY(session::write_log(dir, "warning: punctuation-only transcript rejected\n"));
    yx::ignore_failure(engine::send_notification("no reliable transcription (recording retained)"));
    return session::retain(dir).transform([](const Path&) {});
  }
  if (trimmed.empty()) {
    yx::ignore_failure(engine::send_notification(
        interrupted ? "no reliable transcription (recording retained)" : "no output"));
    return session::retain(dir).transform([](const Path&) {});
  }
  const auto cfg = config::load_config();
  if (!cfg) {
    return std::unexpected(cfg.error());
  }
  if (session::cancel_requested(dir)) {
    return session::clean_payload(dir);
  }
  return transcription::deliver({.runtime_dir = dir,
                                 .config = *cfg,
                                 .output = trimmed,
                                 .retain = true,
                                 .partial = interrupted});
}
} // namespace

bool active(const Path& dir)
{
  return session::current_boot(dir) && std::filesystem::exists(dir / "stream.pid");
}

std::optional<pid_t> live_recorder_pid(const Path& dir)
{
  // Keep the capture PID alongside the worker PID. A missing primary PID
  // file must not prevent the controller from stopping its own recorder.
  std::ifstream in(dir / "stream.pid");
  std::string line;
  if (std::getline(in, line) && std::getline(in, line)) {
    std::istringstream record(line);
    return platform::read_live_process(record);
  }
  return session::live_recorder_pid(dir);
}

yx::Result<void> start(const Path& dir, pid_t recorder)
{
  const auto child = platform::spawn_process_background({"/proc/self/exe", "transcription-worker"},
                                                        (dir / "stream.err").string());
  if (!child) {
    return std::unexpected(child.error());
  }
  const auto worker = platform::process_identity(*child);
  const auto capture = platform::process_identity(recorder);
  const auto saved =
      worker && capture
          ? _write_text(dir / "stream.pid", *worker + "\n" + *capture + "\n")
          : yx::Result<void>(yx::fail(yx::ErrorCode::process, "cannot identify rolling processes"));
  if (!saved) {
    yx::ignore_failure(platform::stop_process(*child, SIGKILL));
    yx::ignore_failure(platform::wait_process(*child));
  }
  return saved;
}

yx::Result<void> cancel_worker(const Path& dir)
{
  const auto pid = _worker_pid(dir);
  if (!pid || !platform::is_process_running(*pid)) {
    return yx::ok();
  }
  const auto stopped = platform::stop_process(*pid, SIGTERM);
  if (!stopped) {
    return std::unexpected(stopped.error());
  }
  for (int i = 0; i < 50 && _worker_pid(dir) == pid; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  if (_worker_pid(dir) == pid) {
    const auto killed = platform::stop_process(*pid, SIGKILL);
    if (!killed) {
      return std::unexpected(killed.error());
    }
    for (int i = 0; i < 200 && _worker_pid(dir) == pid; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (_worker_pid(dir) == pid) {
      return yx::fail(yx::ErrorCode::process, "rolling worker did not exit (recording preserved)");
    }
  }
  return yx::ok();
}

yx::Result<void> stop_and_deliver(const Path& dir)
{
  const auto state_written =
      session::write_state(dir, std::string(constants::runtime::transcribing_state));
  if (!state_written) {
    return std::unexpected(state_written.error());
  }
  const auto stopping = _write_text(dir / "stream.stopping", "");
  if (!stopping) {
    return std::unexpected(stopping.error());
  }
  if (const auto recorder = live_recorder_pid(dir)) {
    const auto stopped = engine::stop_recording(*recorder);
    if (!stopped) {
      return std::unexpected(stopped.error());
    }
    if (!*stopped) {
      return yx::fail(yx::ErrorCode::recorder, "rolling recorder did not stop");
    }
  }
  else {
    // Unexpected capture exit: the outstanding session still owns the
    // decoded prefix, and may have unread PCM. Finish it on this hotkey.
    const auto interrupted = _write_text(dir / "stream.interrupted", "");
    if (!interrupted) {
      return interrupted;
    }
  }
  return _write_text(dir / "stream.finish", "")
      .and_then([&] { return _await_worker(dir); })
      .and_then([&] { return _deliver(dir); });
}

yx::Result<int> run_worker()
{
  const auto dir = platform::get_runtime_directory();
  if (dir.empty()) {
    return yx::fail(yx::ErrorCode::filesystem, "HOME environment variable not set");
  }
  const auto transcript = worker::compute(dir);
  if (session::cancel_requested(dir)) {
    return yx::ok(0);
  }
  if (!transcript) {
    const auto written = _write_text(dir / "stream.failed.tmp", transcript.error().message + "\n");
    if (!written) {
      return std::unexpected(written.error());
    }
    std::error_code error;
    std::filesystem::rename(dir / "stream.failed.tmp", dir / "stream.failed", error);
    if (error) {
      return yx::fail(yx::ErrorCode::filesystem,
                      "cannot publish rolling failure: " + error.message());
    }
    yx::ignore_failure(
        engine::send_notification(std::string(constants::notifications::transcription_failed)));
    return yx::ok(1);
  }
  if (!transcript->warning.empty()) {
    const auto warning = _write_text(dir / "stream.warning", transcript->warning + "\n");
    if (!warning) {
      return std::unexpected(warning.error());
    }
  }
  return _write_text(dir / "stream.done", "").transform([] { return 0; });
}

} // namespace runtime::stream

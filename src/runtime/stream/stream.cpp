#include "runtime/stream/stream.hpp"

#include "constants/constants.hpp"
#include "engine/engine.hpp"
#include "engine/transcription/vad/speech.hpp"
#include "platform/process.hpp"
#include "platform/report.hpp"
#include "runtime/session/session.hpp"
#include "runtime/session/storage.hpp"
#include "runtime/stream/worker.hpp"

#include <chrono>
#include <csignal>
#include <fstream>
#include <iostream>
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

std::string _first_line(const Path& file)
{
  std::ifstream in(file);
  std::string line;
  std::getline(in, line);
  return line;
}

ryx::Result<void, platform::FileFault> _touch(const Path& file)
{
  return platform::write_file(file, "").transform_error(platform::at(file));
}

ryx::Result<void, platform::FileFault> _log(const Path& dir, const std::string& content)
{
  return session::write_log(dir, content)
      .transform([](const Path&) {})
      .transform_error(platform::at(dir / std::string(constants::runtime::error_log_file)));
}

ryx::Result<std::optional<transcription::Delivery>, platform::FileFault> _keep(const Path& dir,
                                                                               bool warned)
{
  return session::retain(dir)
      .transform([warned](const Path& kept) {
        std::cerr << "recording kept in " << kept << '\n';
        engine::notify(warned ? "transcription failed (check " + kept.filename().string() + ")."
                              : "no output");
        return std::optional<transcription::Delivery>{};
      })
      .transform_error(platform::at(dir));
}

bool _waiting(const Path& dir, const std::optional<pid_t>& pid)
{
  return !std::filesystem::exists(dir / "stream.done") &&
         !std::filesystem::exists(dir / "stream.failed") && !session::cancel_requested(dir) &&
         pid && _worker_pid(dir) == pid;
}

// what the recording loses when capture ended early or the WAV had to be salvaged
std::string _warning(const Path& dir)
{
  auto warning = _first_line(dir / "stream.warning");
  if (warning.empty() && std::filesystem::exists(dir / "stream.warning")) {
    warning = "unreadable or empty worker warning";
  }
  if (warning.empty() && (_first_line(dir / "stream.done") == "review" ||
                          !_first_line(dir / "unresolved.tsv").empty()))
  {
    warning = "unresolved transcription";
  }
  if (std::filesystem::exists(dir / "stream.interrupted")) {
    const auto signal = _first_line(dir / "rec.stop");
    const auto reason = signal.empty() ? std::string("recorder exited before stop")
                                       : "recorder required signal " + signal + " to stop";
    warning = warning.empty() ? reason : reason + ". " + warning;
  }
  return warning;
}

ryx::Result<void, std::error_code> _save_pids(const Path& dir, pid_t child, pid_t recorder)
{
  return platform::process_identity(child).and_then([&](const std::string& worker) {
    return platform::process_identity(recorder).and_then([&](const std::string& capture) {
      return platform::write_file(dir / "stream.pid", worker + "\n" + capture + "\n");
    });
  });
}

using Settled = ryx::Result<std::optional<transcription::Delivery>, platform::FileFault>;
Settled _delivery(const Path& dir, const std::string& output, const std::string& warning)
{
  if (output.empty()) {
    return _keep(dir, !warning.empty());
  }
  return ryx::ok(
      std::optional<transcription::Delivery>(transcription::Delivery{.dir = dir,
                                                                     .output = output,
                                                                     .retain = true,
                                                                     .partial = !warning.empty(),
                                                                     .config = {},
                                                                     .clipboard = {},
                                                                     .copied = {},
                                                                     .pipe_failed = false}));
}

auto _report_failure(const Path& dir, platform::Exit code)
{
  return [&dir, code](const auto& failure) {
    // a cancel tears the worker's inputs down on purpose, so nothing failed
    if (session::cancel_requested(dir)) {
      return platform::Exit::ok;
    }
    const auto report = platform::render(failure);
    std::cerr << report << '\n';
    const auto published = platform::replace_file(dir / "stream.failed", report + "\n");
    if (!published) {
      std::cerr << "also couldn't publish the failure for the controller: "
                << platform::describe(published.error()) << '\n';
    }
    engine::notify("transcription interrupted (press hotkey to finish)");
    return code;
  };
}

} // namespace

std::string describe(const WorkerReport& report)
{
  return report.text.empty() ? "the worker exited without a report" : report.text;
}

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

ryx::Result<void, std::error_code> start(const Path& dir, pid_t recorder)
{
  return platform::spawn_process_background({"/proc/self/exe", "transcription-worker"},
                                            (dir / "stream.err").string())
      .and_then([&](pid_t child) {
        auto saved = _save_pids(dir, child, recorder);
        // a worker nobody can find again would decode forever, so it goes now.
        // the failure that got us here is the one worth reporting
        if (!saved && platform::stop_process(child, SIGKILL)) {
          (void)platform::wait_process(child);
        }
        return saved;
      });
}

ryx::Result<void, std::error_code> cancel_worker(const Path& dir)
{
  const auto pid = _worker_pid(dir);
  if (!pid || !platform::is_process_running(*pid)) {
    return ryx::ok();
  }
  const auto gone = [&dir, &pid](int ticks) {
    for (int i = 0; i < ticks && _worker_pid(dir) == pid; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return _worker_pid(dir) != pid;
  };
  return platform::stop_process(*pid, SIGTERM)
      .and_then([&]() -> ryx::Result<void, std::error_code> {
        if (gone(50)) {
          return ryx::ok();
        }
        return platform::stop_process(*pid, SIGKILL);
      })
      .and_then([&]() -> ryx::Result<void, std::error_code> {
        if (!gone(200)) {
          return ryx::err(std::make_error_code(std::errc::timed_out));
        }
        return ryx::ok();
      });
}

ryx::Result<void, platform::FileFault> mark_transcribing(const Path& dir)
{
  return session::write_state(dir, constants::runtime::transcribing_state)
      .transform_error(platform::at(dir))
      .and_then([&dir] { return _touch(dir / "stream.stopping"); });
}

ryx::Result<bool, std::error_code> stop_capture(const Path& dir)
{
  const auto recorder = live_recorder_pid(dir);
  if (!recorder) {
    return ryx::ok(true);
  }
  return engine::stop_recording(*recorder).transform([&](int signal) {
    const auto saved = platform::write_file(dir / "rec.stop", std::to_string(signal) + "\n");
    if (!saved) {
      std::cerr << "[RecorderSignalWriteFailed] " << dir << " signal=" << signal << ' '
                << platform::describe(saved.error()) << '\n';
    }
    return signal != SIGINT || !saved;
  });
}

ryx::Result<void, platform::FileFault> signal_finish(const Path& dir, bool interrupted)
{
  // capture exiting on its own still leaves a decoded prefix and maybe unread
  // PCM, so this hotkey finishes it like any other stop
  auto marked = interrupted ? _touch(dir / "stream.interrupted")
                            : ryx::Result<void, platform::FileFault>(ryx::ok());
  return marked.and_then([&dir] { return _touch(dir / "stream.finish"); });
}

ryx::Result<void, std::error_code> await_worker(const Path& dir)
{
  const auto pid = _worker_pid(dir);
  while (_waiting(dir, pid)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  // stop it before cleanup can remove files the worker still uses
  return cancel_worker(dir);
}

ryx::Result<void, WorkerReport> worker_succeeded(const Path& dir)
{
  if (session::cancel_requested(dir) || (std::filesystem::exists(dir / "stream.done") &&
                                         !std::filesystem::exists(dir / "stream.failed")))
  {
    return ryx::ok();
  }
  return ryx::err(WorkerReport{.text = _first_line(dir / "stream.failed")});
}

ryx::Result<std::optional<transcription::Delivery>, platform::FileFault> settle(const Path& dir)
{
  const auto transcript = dir / "transcript.txt";
  const auto finished = worker_succeeded(dir);
  auto warning = _warning(dir);
  if (!finished && !session::cancel_requested(dir)) {
    warning += "\n[RollingFailed] " + describe(finished.error());
    warning += "\n" + recover_failed_worker(dir);
  }
  if (session::cancel_requested(dir)) {
    engine::notify(constants::notifications::cancelled);
    return session::clean_payload(dir)
        .transform([] { return std::optional<transcription::Delivery>{}; })
        .transform_error(platform::at(dir));
  }
  return platform::read_file(transcript)
      .or_else([](std::error_code error) -> ryx::Result<std::string, std::error_code> {
        if (error == std::errc::no_such_file_or_directory)
          return ryx::ok(std::string{});
        return ryx::err(error);
      })
      .transform_error(platform::at(transcript))
      .and_then([&](const std::string& text) -> Settled {
        const auto output = session::trim(text);
        if (warning.empty() && !output.empty() &&
            engine::transcription::vad::content_units(output) == 0)
          warning = "punctuation-only transcript";
        auto logged =
            warning.empty()
                ? ryx::Result<void, platform::FileFault>(ryx::ok())
                : _log(dir, "warning: " + warning + "\n" + session::recorder_error_text(dir));
        if (!logged)
          std::cerr << platform::describe(logged.error()) << '\n';
        return _delivery(dir, output, warning);
      });
}

platform::Exit run_worker()
{
  using platform::Exit;
  const auto dir = platform::get_runtime_directory();
  // the controller reads stream.failed and reports it as its own failure, so the
  // worker's report goes there and into stream.err
  const auto fail = [&dir](Exit code) {
    return _report_failure(dir, code);
  };
  return worker::compute(dir).match(
      [] { return Exit::ok; }, ryx::on<"ConfigUnreadable">(fail(Exit::config)),
      ryx::on<"ModelUnsupported">(fail(Exit::config)),
      ryx::on<"LanguageUnsupported">(fail(Exit::config)),
      ryx::on<"LanguageNeedsMultilingual">(fail(Exit::config)),
      ryx::on<"ModelNotInstalled">(fail(Exit::config)),
      ryx::on<"VadModelMissing">(fail(Exit::unavailable)),
      ryx::on<"RecordingUnopenable">(fail(Exit::no_input)),
      ryx::on<"RollingFailed">(fail(Exit::software)), ryx::on<"ResultUnpublished">(fail(Exit::io)));
}

} // namespace runtime::stream

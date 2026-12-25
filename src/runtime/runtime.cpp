#include "runtime/runtime.hpp"

#include "constants/constants.hpp"
#include "engine/engine.hpp"
#include "platform/fs.hpp"
#include "platform/report.hpp"
#include "runtime/recording/recording.hpp"
#include "runtime/session/session.hpp"
#include "runtime/session/storage.hpp"
#include "runtime/stream/stream.hpp"
#include "runtime/transcription/transcription.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <ryx/ryx.hpp>
#include <sstream>
#include <string>

namespace runtime {

namespace {

using platform::Exit;
using Path = std::filesystem::path;

std::string _diagnostics(const Path& dir)
{
  std::ostringstream content;
  const auto recorder = session::recorder_error_text(dir);
  if (!recorder.empty()) {
    content << recorder << '\n';
  }
  std::ifstream worker(dir / "stream.err");
  content << worker.rdbuf();
  return content.str();
}

template <class Result> void _also(const Result& result, std::string_view what)
{
  if (!result) {
    std::cerr << "also couldn't " << what << ": " << platform::describe(result.error()) << '\n';
  }
}

void _preserve(const Path& dir, std::string log)
{
  const bool capturing =
      session::current_boot(dir) && !std::filesystem::exists(dir / "stream.finish");
  const auto recorder = capturing ? stream::live_recorder_pid(dir) : std::nullopt;
  if (recorder) {
    if (auto stopped = engine::stop_recording(*recorder); !stopped) {
      _also(session::write_log(
                dir, log + "recorder still running: " + platform::describe(stopped.error()) + '\n'),
            "write the session log");
      return;
    }
  }
  auto worker = stream::cancel_worker(dir);
  if (!worker) {
    log += "worker still running: " + platform::describe(worker.error()) + '\n';
  }
  const auto previous = platform::read_file(dir / std::string(constants::runtime::error_log_file));
  if (previous && !previous->empty())
    log = *previous + "\n" + log;
  _also(session::write_log(dir, log), "write the session log");
  if (!worker) {
    std::cerr << "recording kept in " << dir << '\n';
    return;
  }
  auto kept = session::retain(dir);
  if (kept) {
    std::cerr << "recording kept in " << *kept << '\n';
  }
  _also(kept, "move the session aside");
}

Exit _done()
{
  session::release_lock();
  return Exit::ok;
}

auto _report(Exit code)
{
  return [code](const auto& failure) {
    std::cerr << platform::render(failure) << '\n';
    engine::notify(failure.msg());
    return code;
  };
}

auto _fail(const Path& dir, Exit code)
{
  return [&dir, code](const auto& failure) {
    const auto report = platform::render(failure);
    std::cerr << report << '\n';
    if (std::filesystem::exists(dir)) {
      _preserve(dir, report + '\n' + _diagnostics(dir));
    }
    engine::notify(failure.msg());
    session::release_lock();
    return code;
  };
}

auto _fail_after_capture(const Path& dir, Exit code)
{
  return [&dir, code](const auto& failure) {
    if (!session::cancel_requested(dir)) {
      return _fail(dir, code)(failure);
    }
    const auto cleaned = session::clean_payload(dir);
    if (!cleaned) {
      _also(cleaned, "clean the cancelled session");
      return _fail(dir, code)(failure);
    }
    engine::notify(constants::notifications::cancelled);
    return _done();
  };
}

Exit _deliver(transcription::Delivery delivery)
{
  const auto dir = delivery.dir;
  return transcription::deliver(std::move(delivery))
      .match([] { return _done(); },
             ryx::on<"ConfigUnreadable">(_fail_after_capture(dir, Exit::config)),
             ryx::on<"ClipboardUnavailable">(_fail_after_capture(dir, Exit::unavailable)),
             ryx::on<"ClipboardFailed">(_fail_after_capture(dir, Exit::unavailable)),
             ryx::on<"ClipboardRejected">(_fail_after_capture(dir, Exit::unavailable)),
             ryx::on<"PipeFailed">(_fail_after_capture(dir, Exit::unavailable)),
             ryx::on<"DeliveryUnsettled">(_fail_after_capture(dir, Exit::io)));
}

Exit _delivered(std::optional<transcription::Delivery>& delivery)
{
  return delivery ? _deliver(std::move(*delivery)) : _done();
}

Exit _finish_rolling(const Path& dir)
{
  return stream::finish(dir).match(_delivered, ryx::on<"StateUnwritable">(_fail(dir, Exit::io)),
                                   ryx::on<"StopUnannounced">(_fail(dir, Exit::io)),
                                   ryx::on<"RecorderUnstoppable">(_fail(dir, Exit::software)),
                                   ryx::on<"FinishUnsignalled">(_fail(dir, Exit::io)),
                                   ryx::on<"WorkerUnstoppable">(_fail(dir, Exit::software)),
                                   ryx::on<"SessionUnsettled">(_fail(dir, Exit::io)));
}

Exit _transcribe(const Path& dir, pid_t recorder)
{
  return transcription::stop_and_transcribe(dir, recorder)
      .match(_delivered, ryx::on<"RecorderUnstoppable">(_fail(dir, Exit::software)),
             ryx::on<"StateUnwritable">(_fail(dir, Exit::io)),
             ryx::on<"ConfigUnreadable">(_fail(dir, Exit::config)),
             ryx::on<"ModelNotInstalled">(_fail(dir, Exit::config)),
             ryx::on<"VadModelMissing">(_fail(dir, Exit::unavailable)),
             ryx::on<"RecordingUntranscribable">(_fail_after_capture(dir, Exit::data)),
             ryx::on<"SessionUnsettled">(_fail(dir, Exit::io)));
}

Exit _start(const Path& dir)
{
  return recording::start(dir).match(
      [] {
        engine::notify("recording...");
        return _done();
      },
      ryx::on<"ConfigUnreadable">(_fail(dir, Exit::config)),
      ryx::on<"ModelUnsupported">(_fail(dir, Exit::config)),
      ryx::on<"LanguageUnsupported">(_fail(dir, Exit::config)),
      ryx::on<"LanguageNeedsMultilingual">(_fail(dir, Exit::config)),
      ryx::on<"ModelNotInstalled">(_fail(dir, Exit::config)),
      ryx::on<"VadModelMissing">(_fail(dir, Exit::unavailable)),
      ryx::on<"SessionUnprepared">(_fail(dir, Exit::io)),
      ryx::on<"RecorderUnavailable">(_fail(dir, Exit::unavailable)),
      ryx::on<"RecorderExited">(_fail(dir, Exit::unavailable)),
      ryx::on<"RecorderPidWriteFailed">(_fail(dir, Exit::io)),
      ryx::on<"SessionUnwritable">(_fail(dir, Exit::io)),
      ryx::on<"WorkerUnstarted">(_fail(dir, Exit::software)));
}

Exit _toggle(const Path& dir)
{
  if (stream::active(dir)) {
    return _finish_rolling(dir);
  }
  const auto recorder = session::current_boot(dir) ? session::live_recorder_pid(dir) : std::nullopt;
  return recorder ? _transcribe(dir, *recorder) : _start(dir);
}

auto _mark_cancel(const Path& dir, bool worker_running)
{
  return ryx::run<"CancelUnmarked">([&dir, worker_running]() -> ryx::Result<void, std::error_code> {
           if (!worker_running) {
             return ryx::ok();
           }
           return session::create_cancel_marker(dir).transform([](bool) {});
         })
      .msg<"couldn't mark the session cancelled">();
}

Exit _cancel_recording(const Path& dir)
{
  const bool rolling = stream::active(dir);
  const auto recorder = rolling ? stream::live_recorder_pid(dir) : session::live_recorder_pid(dir);
  if (!recorder && !rolling) {
    return _done();
  }
  return _mark_cancel(dir, rolling)
      .next([recorder] { return session::stop_recorder(recorder); })
      .next<"SessionUncleaned">([&](std::optional<int>) { return session::clean_payload(dir); })
      .msg<"couldn't clean up the cancelled session">()
      .ctx(dir)
      .match(
          [] {
            engine::notify(constants::notifications::cancelled);
            return _done();
          },
          ryx::on<"CancelUnmarked">(_fail(dir, Exit::io)),
          ryx::on<"RecorderUnstoppable">(_fail(dir, Exit::software)),
          ryx::on<"SessionUncleaned">(_fail(dir, Exit::io)));
}

Exit _cancel_transcribing(const Path& dir)
{
  return _mark_cancel(dir, true).ctx(dir).match([] { return Exit::ok; },
                                                ryx::on<"CancelUnmarked">(_report(Exit::io)));
}

using Locked = Exit (*)(const Path&);

Exit _locked(const Path& dir, Locked locked, Locked busy)
{
  return ryx::run<"LockUnavailable">([&dir] { return session::acquire_lock(dir); })
      .msg<"couldn't take the session lock">()
      .ctx(dir)
      .match([&](bool held) { return held ? locked(dir) : busy(dir); },
             ryx::on<"LockUnavailable">(_report(Exit::io)));
}

Exit _busy([[maybe_unused]] const Path& dir)
{
  return Exit::ok;
}

} // namespace

std::string status()
{
  return session::status_for(platform::get_runtime_directory());
}

Exit toggle()
{
  return _locked(platform::get_runtime_directory(), _toggle, _busy);
}

Exit cancel()
{
  const auto dir = platform::get_runtime_directory();
  const auto state = session::status_for(dir);
  if (state == constants::runtime::transcribing_state) {
    return _cancel_transcribing(dir);
  }
  if (state != constants::runtime::recording_state) {
    return Exit::ok;
  }
  // the lock may be held because recording just turned into transcribing
  return _locked(dir, _cancel_recording, [](const Path& busy) {
    return session::status_for(busy) == constants::runtime::transcribing_state
               ? _cancel_transcribing(busy)
               : Exit::ok;
  });
}

Exit run_worker()
{
  return stream::run_worker();
}

} // namespace runtime

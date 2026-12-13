#ifndef ASRYX_RUNTIME_STREAM_HPP
#define ASRYX_RUNTIME_STREAM_HPP

#include "platform/exit.hpp"
#include "platform/fs.hpp"
#include "runtime/transcription/transcription.hpp"

#include <filesystem>
#include <optional>
#include <ryx/ryx.hpp>
#include <string>
#include <sys/types.h>
#include <system_error>

namespace runtime::stream {

// what the worker published in stream.failed. it's another process's report, so
// the text is the cause as it arrived
struct WorkerReport
{
  std::string text;
};

std::string describe(const WorkerReport& report);

bool active(const std::filesystem::path& dir);
std::optional<pid_t> live_recorder_pid(const std::filesystem::path& dir);
// spawns the worker and records the worker and recorder identities next to each other
ryx::Result<void, std::error_code> start(const std::filesystem::path& dir, pid_t recorder);
// fails with timed_out when the worker outlives SIGKILL
ryx::Result<void, std::error_code> cancel_worker(const std::filesystem::path& dir);

ryx::Result<void, platform::FileFault> mark_transcribing(const std::filesystem::path& dir);
// true if capture ended early, needed escalation, or its stop could not be verified
ryx::Result<bool, std::error_code> stop_capture(const std::filesystem::path& dir);
ryx::Result<void, platform::FileFault> signal_finish(const std::filesystem::path& dir,
                                                     bool interrupted);
ryx::Result<void, std::error_code> await_worker(const std::filesystem::path& dir);
ryx::Result<void, WorkerReport> worker_succeeded(const std::filesystem::path& dir);
// nothing left to deliver once a cancel, an empty transcript or a rejected one is settled
ryx::Result<std::optional<transcription::Delivery>, platform::FileFault>
settle(const std::filesystem::path& dir);

// the controller's half of a rolling recording: stop capture, let the worker
// finish, and settle what it produced
inline auto finish(const std::filesystem::path& dir)
{
  return ryx::run<"StateUnwritable">([dir] { return mark_transcribing(dir); })
      .msg<"couldn't record the transcribing state">()
      .next<"RecorderUnstoppable">([dir] { return stop_capture(dir); })
      .msg<"the recorder didn't stop, the recording is kept">()
      .next<"FinishUnsignalled">(
          [dir](bool interrupted) { return signal_finish(dir, interrupted); })
      .msg<"couldn't signal the rolling worker to finish">()
      .next<"WorkerUnstoppable">([dir] { return await_worker(dir); })
      .msg<"the rolling worker didn't exit, the recording is kept">()
      .next<"RollingFailed">([dir] { return worker_succeeded(dir); })
      .msg<"rolling transcription failed">()
      .next<"SessionUnsettled">([dir] { return settle(dir); })
      .msg<"couldn't settle the transcription session">()
      .ctx(dir);
}

platform::Exit run_worker();

} // namespace runtime::stream
#endif

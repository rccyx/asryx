#ifndef ASRYX_RUNTIME_STREAM_HPP
#define ASRYX_RUNTIME_STREAM_HPP

#include "platform/exit.hpp"
#include "platform/fs.hpp"
#include "runtime/session/session.hpp"
#include "runtime/transcription/transcription.hpp"

#include <filesystem>
#include <optional>
#include <ryx/ryx.hpp>
#include <string>
#include <sys/types.h>
#include <system_error>

namespace runtime::stream {

bool active(const std::filesystem::path& dir);
std::string recover_failed_worker(const std::filesystem::path& dir);
std::optional<pid_t> live_recorder_pid(const std::filesystem::path& dir);
ryx::Result<void, std::error_code> start(const std::filesystem::path& dir, pid_t recorder);
ryx::Result<void, std::error_code> cancel_worker(const std::filesystem::path& dir);

ryx::Result<void, platform::FileFault> signal_finish(const std::filesystem::path& dir,
                                                     std::optional<int> signal);
ryx::Result<void, std::error_code> await_worker(const std::filesystem::path& dir);
ryx::Result<std::optional<transcription::Delivery>, platform::FileFault>
settle(const std::filesystem::path& dir);

inline auto finish(const std::filesystem::path& dir)
{
  return session::mark_transcribing(dir)
      .next<"StopUnannounced">([dir] {
        const auto marker = dir / "stream.stopping";
        return platform::write_file(marker, "").transform_error(platform::at(marker));
      })
      .msg<"couldn't tell the rolling worker to pause">()
      .next([dir] { return session::stop_recorder(live_recorder_pid(dir)); })
      .next<"FinishUnsignalled">(
          [dir](std::optional<int> signal) { return signal_finish(dir, signal); })
      .msg<"couldn't signal the rolling worker to finish">()
      .next<"WorkerUnstoppable">([dir] { return await_worker(dir); })
      .msg<"the rolling worker didn't exit, the recording is kept">()
      .next([dir] { return transcription::settled([dir] { return settle(dir); }); })
      .ctx(dir);
}

platform::Exit run_worker();

} // namespace runtime::stream
#endif

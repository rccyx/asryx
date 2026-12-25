#ifndef ASRYX_RUNTIME_SESSION_SESSION_HPP
#define ASRYX_RUNTIME_SESSION_SESSION_HPP

#include "constants/constants.hpp"
#include "engine/engine.hpp"

#include <filesystem>
#include <optional>
#include <ryx/ryx.hpp>
#include <string>
#include <sys/types.h>
#include <system_error>

namespace runtime::session {

std::filesystem::path cancel_marker_path(const std::filesystem::path& runtime_dir);
std::filesystem::path recorder_wav_path(const std::filesystem::path& runtime_dir);
std::filesystem::path recorder_error_path(const std::filesystem::path& runtime_dir);
std::filesystem::path recorder_pid_path(const std::filesystem::path& runtime_dir);

ryx::Result<bool, std::error_code> acquire_lock(const std::filesystem::path& runtime_dir);
void release_lock();
std::optional<pid_t> live_recorder_pid(const std::filesystem::path& runtime_dir);
ryx::Result<void, std::error_code> write_recorder_pid(const std::filesystem::path& runtime_dir,
                                                      pid_t pid);

ryx::Result<void, std::error_code> clean_payload(const std::filesystem::path& runtime_dir);
ryx::Result<void, std::error_code> write_state(const std::filesystem::path& runtime_dir,
                                               std::string_view state);
std::string status_for(const std::filesystem::path& runtime_dir);
bool wait_for_idle(const std::filesystem::path& runtime_dir);

ryx::Result<bool, std::error_code> create_cancel_marker(const std::filesystem::path& runtime_dir);
bool cancel_requested(const std::filesystem::path& runtime_dir);

std::string trim(std::string value);
std::string recorder_error_text(const std::filesystem::path& runtime_dir);
ryx::Result<std::filesystem::path, std::error_code>
write_log(const std::filesystem::path& runtime_dir, const std::string& content);

inline auto mark_transcribing(const std::filesystem::path& dir)
{
  return ryx::run<"StateUnwritable">(
             [dir] { return write_state(dir, constants::runtime::transcribing_state); })
      .msg<"couldn't record the transcribing state">();
}

inline auto stop_recorder(std::optional<pid_t> recorder)
{
  return ryx::run<"RecorderUnstoppable">(
             [recorder]() -> ryx::Result<std::optional<int>, std::error_code> {
               if (!recorder) {
                 return ryx::ok(std::optional<int>{});
               }
               return engine::stop_recording(*recorder).transform(
                   [](int signal) { return std::optional<int>(signal); });
             })
      .msg<"the recorder didn't stop, the recording is kept">();
}

} // namespace runtime::session

#endif // ASRYX_RUNTIME_SESSION_SESSION_HPP

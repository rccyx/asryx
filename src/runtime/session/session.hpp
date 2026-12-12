#ifndef ASRYX_RUNTIME_SESSION_SESSION_HPP
#define ASRYX_RUNTIME_SESSION_SESSION_HPP

#include <filesystem>
#include <optional>
#include <ryx/result.hpp>
#include <string>
#include <sys/types.h>
#include <system_error>

namespace runtime::session {

std::filesystem::path cancel_marker_path(const std::filesystem::path& runtime_dir);
std::filesystem::path recorder_wav_path(const std::filesystem::path& runtime_dir);
std::filesystem::path recorder_error_path(const std::filesystem::path& runtime_dir);
std::filesystem::path recorder_pid_path(const std::filesystem::path& runtime_dir);

// false when another asryx invocation already holds the lock
ryx::Result<bool, std::error_code> acquire_lock(const std::filesystem::path& runtime_dir);
void release_lock();
std::optional<pid_t> live_recorder_pid(const std::filesystem::path& runtime_dir);
ryx::Result<void, std::error_code> write_recorder_pid(const std::filesystem::path& runtime_dir,
                                                      pid_t pid);

// stops the worker first, so nothing is still writing into what gets deleted
ryx::Result<void, std::error_code> clean_payload(const std::filesystem::path& runtime_dir);
ryx::Result<void, std::error_code> write_state(const std::filesystem::path& runtime_dir,
                                               std::string_view state);
std::string status_for(const std::filesystem::path& runtime_dir);
bool wait_for_idle(const std::filesystem::path& runtime_dir);

// false when a cancel is already pending or the session is already gone
ryx::Result<bool, std::error_code> create_cancel_marker(const std::filesystem::path& runtime_dir);
bool cancel_requested(const std::filesystem::path& runtime_dir);

std::string trim(std::string value);
std::string recorder_error_text(const std::filesystem::path& runtime_dir);
ryx::Result<std::filesystem::path, std::error_code>
write_log(const std::filesystem::path& runtime_dir, const std::string& content);

} // namespace runtime::session

#endif // ASRYX_RUNTIME_SESSION_SESSION_HPP

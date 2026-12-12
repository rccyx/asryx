#ifndef ASRYX_RUNTIME_SESSION_STORAGE_HPP
#define ASRYX_RUNTIME_SESSION_STORAGE_HPP

#include <filesystem>
#include <ryx/result.hpp>
#include <system_error>

namespace runtime::session {

// called under the controller lock, only after checking for live capture
ryx::Result<void, std::error_code> prepare(const std::filesystem::path& dir);
// moves the session aside under a timestamp and answers where it went
ryx::Result<std::filesystem::path, std::error_code> retain(const std::filesystem::path& dir);
bool current_boot(const std::filesystem::path& dir);
ryx::Result<void, std::error_code> expire(const std::filesystem::path& dir);

} // namespace runtime::session

#endif

#ifndef ASRYX_RUNTIME_SESSION_STORAGE_HPP
#define ASRYX_RUNTIME_SESSION_STORAGE_HPP

#include <filesystem>
#include <ryx/result.hpp>
#include <system_error>

namespace runtime::session {

// only safe under the session lock with nothing recording
ryx::Result<void, std::error_code> prepare(const std::filesystem::path& dir);
ryx::Result<std::filesystem::path, std::error_code> retain(const std::filesystem::path& dir);
bool current_boot(const std::filesystem::path& dir);
ryx::Result<void, std::error_code> expire(const std::filesystem::path& dir);

} // namespace runtime::session

#endif

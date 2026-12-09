#ifndef ASRYX_RUNTIME_SESSION_STORAGE_HPP
#define ASRYX_RUNTIME_SESSION_STORAGE_HPP

#include "error.hpp"

#include <filesystem>

namespace runtime::session {

yx::Result<void> prepare(const std::filesystem::path& dir);
yx::Result<std::filesystem::path> retain(const std::filesystem::path& dir);
bool current_boot(const std::filesystem::path& dir);
yx::Result<void> expire(const std::filesystem::path& dir);

} // namespace runtime::session

#endif

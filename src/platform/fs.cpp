#include "platform/fs.hpp"

#include "constants/constants.hpp"

#include <cstdlib>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace platform {

namespace {

yx::Result<std::filesystem::path> _require_home_path()
{
  const char* const home = std::getenv("HOME");
  if (!home || *home == '\0') {
    return yx::fail(yx::ErrorCode::filesystem, "HOME environment variable not set");
  }

  return yx::ok(std::filesystem::path(home));
}

} // namespace

yx::Result<std::filesystem::path> get_home_relative_path(const std::string& rel_path)
{
  return _require_home_path().transform(
      [&rel_path](const std::filesystem::path& home) { return home / rel_path; });
}

std::filesystem::path get_runtime_directory()
{
  const auto home = _require_home_path();
  return home ? *home / constants::runtime::state_dir_rel / "sessions" / "active"
              : std::filesystem::path{};
}

bool is_owned_path(const std::filesystem::path& path)
{
  std::filesystem::path canonical_path = std::filesystem::weakly_canonical(path);
  const auto home_path = _require_home_path();
  if (!home_path) {
    return false;
  }

  std::vector<std::filesystem::path> allowed =
      constants::paths::owned_home_paths(std::filesystem::weakly_canonical(*home_path));

  for (const auto& prefix : allowed) {
    const std::filesystem::path canonical_prefix = std::filesystem::weakly_canonical(prefix);
    const auto relative_path = canonical_path.lexically_relative(canonical_prefix);
    if (!relative_path.empty() && relative_path.string().find("..") == std::string::npos) {
      return true;
    }
  }

  return false;
}

yx::Result<void> safe_delete_file(const std::filesystem::path& path)
{
  if (!is_owned_path(path)) {
    return yx::fail(yx::ErrorCode::filesystem,
                    "Permission denied: path is not owned by asryx: " + path.string());
  }

  std::error_code error;
  const auto status = std::filesystem::symlink_status(path, error);
  if (error == std::errc::no_such_file_or_directory) {
    return yx::ok();
  }

  if (error) {
    return yx::fail(yx::ErrorCode::filesystem,
                    "failed to inspect file for deletion: " + error.message());
  }

  if (!std::filesystem::exists(status)) {
    return yx::ok();
  }

  std::filesystem::remove(path, error);
  if (error) {
    return yx::fail(yx::ErrorCode::filesystem, "failed to delete file: " + error.message());
  }

  return yx::ok();
}

yx::Result<void> safe_delete_directory(const std::filesystem::path& path)
{
  if (!is_owned_path(path)) {
    return yx::fail(yx::ErrorCode::filesystem,
                    "Permission denied: path is not owned by asryx: " + path.string());
  }

  std::error_code error;
  if (std::filesystem::exists(path, error)) {
    std::filesystem::remove_all(path, error);
    if (error) {
      return yx::fail(yx::ErrorCode::filesystem, "failed to delete directory: " + error.message());
    }
  }

  if (error) {
    return yx::fail(yx::ErrorCode::filesystem,
                    "failed to inspect directory for deletion: " + error.message());
  }

  return yx::ok();
}

} // namespace platform

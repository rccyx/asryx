#include "runtime/session/storage.hpp"

#include "platform/fs.hpp"
#include "platform/process.hpp"

#include <chrono>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/stat.h>

namespace runtime::session {

namespace {

using Path = std::filesystem::path;

std::string _timestamp()
{
  const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm local{};
  localtime_r(&now, &local);
  std::ostringstream name;
  name << std::put_time(&local, "%Y-%m-%d_%H-%M-%S");
  return name.str();
}

bool _archive_name(const std::string& name)
{
  constexpr std::string_view STAMP_PATTERN = "0000-00-00_00-00-00";
  constexpr auto STAMP_SIZE = STAMP_PATTERN.size();
  if (name.size() < STAMP_SIZE) {
    return false;
  }
  for (std::size_t i = 0; i < STAMP_SIZE; ++i) {
    const char expected = STAMP_PATTERN[i];
    if (expected == '0' ? (name[i] < '0' || name[i] > '9') : name[i] != expected) {
      return false;
    }
  }
  if (name.size() == STAMP_SIZE) {
    return true;
  }
  return name[STAMP_SIZE] == '-' && name.size() > STAMP_SIZE + 1 &&
         name.find_first_not_of("0123456789", STAMP_SIZE + 1) == std::string::npos;
}

} // namespace

bool current_boot(const Path& dir)
{
  std::ifstream file(dir / "boot");
  std::string saved;
  file >> saved;
  return !saved.empty() && saved == platform::boot_id();
}

yx::Result<Path> retain(const Path& dir)
{
  const auto parent = dir.parent_path();
  const auto stamp = _timestamp();
  for (unsigned int suffix = 0;; ++suffix) {
    const auto target = parent / (stamp + (suffix == 0 ? "" : "-" + std::to_string(suffix)));
    std::error_code ec;
    if (std::filesystem::exists(std::filesystem::symlink_status(target, ec))) {
      continue;
    }
    if (ec && ec != std::errc::no_such_file_or_directory) {
      return yx::fail(yx::ErrorCode::filesystem, "cannot inspect recovery path: " + ec.message());
    }
    // Same filesystem: one rename retains audio, partial text and diagnostics.
    std::filesystem::rename(dir, target, ec);
    if (ec) {
      return yx::fail(yx::ErrorCode::filesystem, "cannot retain session: " + ec.message());
    }
    // Archive age starts at the failure, not the first sample.
    std::filesystem::last_write_time(target, std::filesystem::file_time_type::clock::now(), ec);
    return yx::ok(target);
  }
}

yx::Result<void> expire(const Path& dir)
{
  const auto parent = dir.parent_path();
  const auto cutoff = std::filesystem::file_time_type::clock::now() - std::chrono::days(10);
  std::error_code ec;
  std::filesystem::directory_iterator entries(parent, ec);
  if (ec) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot inspect sessions: " + ec.message());
  }
  for (; entries != std::filesystem::directory_iterator{}; entries.increment(ec)) {
    if (ec) {
      break;
    }
    const auto& entry = *entries;
    if (!_archive_name(entry.path().filename().string()) ||
        !std::filesystem::is_directory(entry.symlink_status(ec)))
    {
      ec.clear();
      continue;
    }
    const auto age = entry.last_write_time(ec);
    if (!ec && age <= cutoff) {
      YX_TRY(platform::safe_delete_directory(entry.path()));
    }
    ec.clear();
  }
  if (ec) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot inspect sessions: " + ec.message());
  }
  return yx::ok();
}

yx::Result<void> prepare(const Path& dir)
{
  // Called under the controller lock, only after checking for live capture.
  if (std::filesystem::exists(dir)) {
    YX_TRY(retain(dir));
  }
  YX_TRY(expire(dir));
  if (::mkdir(dir.c_str(), 0700) != 0) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot create recording session");
  }
  const auto boot = platform::boot_id();
  std::ofstream marker(dir / "boot");
  if (boot.empty() || !(marker << boot << '\n') || !marker.flush()) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot identify recording session");
  }
  return yx::ok();
}

} // namespace runtime::session

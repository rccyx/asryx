#include "runtime/session/storage.hpp"

#include "platform/fs.hpp"
#include "platform/process.hpp"
#include "platform/result.hpp"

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

std::string _timestamp(std::filesystem::file_time_type time)
{
  const auto finished = std::chrono::file_clock::to_sys(time);
  const auto now = std::chrono::system_clock::to_time_t(
      std::chrono::time_point_cast<std::chrono::system_clock::duration>(finished));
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

namespace {
ryx::Result<void, std::error_code> _archive(const Path& latest)
{
  std::error_code error;
  const auto status = std::filesystem::symlink_status(latest, error);
  if (status.type() == std::filesystem::file_type::not_found) {
    return ryx::ok();
  }
  const auto finished = std::filesystem::last_write_time(latest, error);
  if (error) {
    return ryx::err(error);
  }
  const auto stamp = _timestamp(finished);
  for (unsigned int suffix = 0;; ++suffix) {
    const auto target =
        latest.parent_path() / (stamp + (suffix == 0 ? "" : "-" + std::to_string(suffix)));
    if (std::filesystem::exists(std::filesystem::symlink_status(target, error))) {
      continue;
    }
    if (error && error != std::errc::no_such_file_or_directory) {
      return ryx::err(error);
    }
    return platform::checked(
        [&](std::error_code& renamed) { std::filesystem::rename(latest, target, renamed); });
  }
}
} // namespace

ryx::Result<Path, std::error_code> retain(const Path& dir)
{
  const auto latest = dir.parent_path() / "latest";
  return _archive(latest)
      .and_then([&] {
        return platform::checked(
            [&](std::error_code& renamed) { std::filesystem::rename(dir, latest, renamed); });
      })
      .transform([&latest] {
        std::error_code ignored;
        std::filesystem::last_write_time(latest, std::filesystem::file_time_type::clock::now(),
                                         ignored);
        return latest;
      });
}

namespace {
bool _expired(const std::filesystem::directory_entry& entry, std::filesystem::file_time_type cutoff)
{
  std::error_code skipped;
  if (!_archive_name(entry.path().filename().string()) ||
      !std::filesystem::is_directory(entry.symlink_status(skipped)))
  {
    return false;
  }
  const auto age = entry.last_write_time(skipped);
  return !skipped && age <= cutoff;
}
} // namespace

ryx::Result<void, std::error_code> expire(const Path& dir)
{
  const auto cutoff = std::filesystem::file_time_type::clock::now() - std::chrono::days(10);
  std::error_code error;
  std::filesystem::directory_iterator entries(dir.parent_path(), error);
  for (; !error && entries != std::filesystem::directory_iterator{}; entries.increment(error)) {
    const auto& entry = *entries;
    if (!_expired(entry, cutoff))
      continue;
    if (auto deleted = platform::safe_delete_directory(entry.path()); !deleted) {
      return deleted;
    }
  }
  if (error) {
    return ryx::err(error);
  }
  return ryx::ok();
}

ryx::Result<void, std::error_code> prepare(const Path& dir)
{
  auto retained = std::filesystem::exists(dir) ? retain(dir).transform([](const Path&) {})
                                               : ryx::Result<void, std::error_code>(ryx::ok());
  return retained.and_then([&dir] { return expire(dir); })
      .and_then([&dir] { return platform::sys(::mkdir(dir.c_str(), 0700)); })
      .and_then([&dir](int) -> ryx::Result<void, std::error_code> {
        // without a boot id the session can't later tell a stale pid from a live one
        const auto boot = platform::boot_id();
        if (boot.empty()) {
          return ryx::err(std::make_error_code(std::errc::no_such_file_or_directory));
        }
        return platform::write_file(dir / "boot", boot + "\n");
      });
}

} // namespace runtime::session

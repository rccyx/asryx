#ifndef ASRYX_PLATFORM_FS_HPP
#define ASRYX_PLATFORM_FS_HPP

#include <filesystem>
#include <ryx/ryx.hpp>
#include <string>
#include <string_view>
#include <system_error>

namespace platform {

struct FileFault
{
  std::filesystem::path path;
  std::error_code cause;
  std::string_view operation{};
};

inline auto at(std::filesystem::path path)
{
  return [path = std::move(path)](std::error_code cause) {
    return FileFault{.path = path, .cause = cause};
  };
}

ryx::Result<std::filesystem::path, std::string> home();
std::filesystem::path home_directory();
std::filesystem::path get_home_relative_path(const std::string& rel_path);
std::filesystem::path get_runtime_directory();
bool is_owned_path(const std::filesystem::path& path);

ryx::Result<std::string, std::error_code> read_file(const std::filesystem::path& path);
ryx::Result<void, std::error_code> write_file(const std::filesystem::path& path,
                                              const std::string& content);
ryx::Result<void, std::error_code> replace_file(const std::filesystem::path& path,
                                                const std::string& content);
ryx::Result<void, std::error_code> create_directories(const std::filesystem::path& path);
ryx::Result<void, std::error_code> safe_delete_file(const std::filesystem::path& path);
ryx::Result<void, std::error_code> safe_delete_directory(const std::filesystem::path& path);

} // namespace platform

#endif // ASRYX_PLATFORM_FS_HPP

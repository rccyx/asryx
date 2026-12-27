#include "platform/process.hpp"

#include <cstdlib>
#include <filesystem>
#include <sstream>
#include <string>
#include <unistd.h>

namespace platform {

namespace {

bool _is_executable_file(const std::filesystem::path& path)
{
  std::error_code error;
  return std::filesystem::is_regular_file(path, error) && access(path.c_str(), X_OK) == 0;
}

} // namespace

bool command_exists(const std::string& name)
{
  if (name.empty()) {
    return false;
  }

  if (name.find('/') != std::string::npos) {
    return _is_executable_file(name);
  }

  const char* const path_value = std::getenv("PATH");
  if (path_value == nullptr || *path_value == '\0') {
    return false;
  }

  std::istringstream path_stream(path_value);
  std::string directory;
  while (std::getline(path_stream, directory, ':')) {
    if (_is_executable_file(std::filesystem::path(directory.empty() ? "." : directory) / name)) {
      return true;
    }
  }

  return false;
}

ryx::Result<void, ExitStatus> succeeded(ExitStatus status)
{
  if (status.code != 0 || status.signal != 0) {
    return ryx::err(status);
  }

  return ryx::ok();
}

} // namespace platform

#include "platform/report.hpp"

// strerrorname_np and sigabbrev_np are glibc extensions that only string.h declares
#include <string.h> // NOLINT(hicpp-deprecated-headers,modernize-deprecated-headers)
#include <string>

namespace platform {

std::string describe(const std::error_code& cause)
{
  // strerror for the reader, the symbolic errno name for whoever greps for it
  const char* const name = strerrorname_np(cause.value());
  return cause.message() + (name != nullptr ? " (" + std::string(name) + ")" : "");
}

std::string describe(const ExitStatus& status)
{
  if (status.signal != 0) {
    const char* const name = sigabbrev_np(status.signal);
    return "killed by signal " + std::to_string(status.signal) +
           (name != nullptr ? " (SIG" + std::string(name) + ")" : "");
  }
  return "exited with status " + std::to_string(status.code);
}

std::string describe(const FileFault& fault)
{
  auto detail = describe(fault.path) + ": " + describe(fault.cause);
  if (!fault.operation.empty())
    detail += " [" + std::string(fault.operation) + "]";
  return detail;
}

std::string describe(const std::filesystem::path& path)
{
  return "'" + path.string() + "'";
}

std::string describe(const std::string& value)
{
  return "'" + value + "'";
}

std::string describe(std::string_view value)
{
  return std::string(value);
}

} // namespace platform

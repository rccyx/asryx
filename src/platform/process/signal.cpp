#include "platform/process.hpp"

#include <cerrno>
#include <cstring>
#include <fstream>
#include <string>
// kill is declared by posix in signal.h.
// NOLINTNEXTLINE(hicpp-deprecated-headers, modernize-deprecated-headers)
#include <signal.h>

namespace platform {

bool is_process_running(pid_t pid)
{
  if (pid <= 0) {
    return false;
  }

  if (kill(pid, 0) != 0 && errno == ESRCH) {
    return false;
  }

  std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
  std::string line;
  if (std::getline(stat, line)) {
    const auto close = line.rfind(')');
    if (close != std::string::npos && close + 2 < line.size()) {
      return line[close + 2] != 'Z' && line[close + 2] != 'X';
    }
  }
  // A failed /proc read is inconclusive. Only ESRCH proves disappearance.
  return kill(pid, 0) == 0 || errno != ESRCH;
}

yx::Result<bool> stop_process(pid_t pid, int sig)
{
  if (pid <= 0) {
    return yx::fail(yx::ErrorCode::process, "invalid process id");
  }

  if (kill(pid, sig) == 0) {
    return yx::ok(true);
  }

  if (errno == ESRCH) {
    return yx::ok(true);
  }

  return yx::fail(yx::ErrorCode::process,
                  "failed to signal process: " + std::string(std::strerror(errno)));
}

} // namespace platform

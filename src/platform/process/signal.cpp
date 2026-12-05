#include "platform/process.hpp"

#include <cerrno>
#include <cstring>
#include <fstream>
#include <sstream>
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

std::string boot_id()
{
  std::ifstream file("/proc/sys/kernel/random/boot_id");
  std::string id;
  file >> id;
  return id;
}

yx::Result<std::string> process_identity(pid_t pid)
{
  std::ifstream file("/proc/" + std::to_string(pid) + "/stat");
  std::string line;
  if (pid <= 0 || !std::getline(file, line)) {
    return yx::fail(yx::ErrorCode::process, "cannot identify process " + std::to_string(pid));
  }
  const auto close = line.rfind(')');
  if (close == std::string::npos || close + 2 >= line.size()) {
    return yx::fail(yx::ErrorCode::process, "invalid process stat");
  }
  std::istringstream fields(line.substr(close + 2));
  std::string field;
  // /proc/pid/stat field 22 is the start time; field 3 follows the command.
  for (int index = 3; index <= 22; ++index) {
    if (!(fields >> field)) {
      return yx::fail(yx::ErrorCode::process, "cannot identify process start time");
    }
  }
  const auto boot = boot_id();
  if (boot.empty()) {
    return yx::fail(yx::ErrorCode::process, "cannot identify current boot");
  }
  return yx::ok(std::to_string(pid) + " " + field + " " + boot);
}

std::optional<pid_t> read_live_process(std::istream& input)
{
  pid_t pid = 0;
  std::string start;
  std::string boot;
  if (!(input >> pid >> start >> boot) || !is_process_running(pid)) {
    return std::nullopt;
  }
  const auto actual = process_identity(pid);
  if (actual && *actual == std::to_string(pid) + " " + start + " " + boot) {
    return pid;
  }
  return std::nullopt;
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

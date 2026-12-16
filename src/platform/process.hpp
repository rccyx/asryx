#ifndef ASRYX_PLATFORM_PROCESS_HPP
#define ASRYX_PLATFORM_PROCESS_HPP

#include <chrono>
#include <csignal>
#include <istream>
#include <optional>
#include <ryx/result.hpp>
#include <string>
#include <sys/types.h> // IWYU pragma: keep  // pid_t
#include <system_error>
#include <vector>

namespace platform {

// how a child ended. signal is non-zero when it was killed instead of exiting
struct ExitStatus
{
  int code = 0;
  int signal = 0;
};

bool command_exists(const std::string& name);
ryx::Result<pid_t, std::error_code> spawn_process_background(const std::vector<std::string>& argv,
                                                             const std::string& redirect_file = "");
ryx::Result<ExitStatus, std::error_code> wait_process(pid_t pid);
ryx::Result<ExitStatus, std::error_code> run_process_blocking(const std::vector<std::string>& argv);
ryx::Result<ExitStatus, std::error_code>
run_process_with_stdin(const std::vector<std::string>& argv, const std::string& input);
ryx::Result<ExitStatus, std::error_code>
run_process_with_stdin(const std::vector<std::string>& argv, const std::string& input,
                       const std::string& cancel_marker,
                       std::chrono::milliseconds timeout = std::chrono::milliseconds::max());
// the failure is the status itself, so a stage can turn a non-zero exit into its own tag
ryx::Result<void, ExitStatus> succeeded(ExitStatus status);
bool is_process_running(pid_t pid);
std::string boot_id();
ryx::Result<std::string, std::error_code> process_identity(pid_t pid);
std::optional<pid_t> read_live_process(std::istream& input);
ryx::Result<void, std::error_code> stop_process(pid_t pid, int sig = SIGINT);

} // namespace platform

#endif // ASRYX_PLATFORM_PROCESS_HPP

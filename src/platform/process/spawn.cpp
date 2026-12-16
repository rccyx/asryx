#include "platform/process.hpp"
#include "platform/process/exec.hpp"

#include <cerrno>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace platform {

ryx::Result<pid_t, std::error_code> spawn_process_background(const std::vector<std::string>& argv,
                                                             const std::string& redirect_file)
{
  return process_detail::launch(argv, [&redirect_file] {
    // a hotkey or terminal invocation must not own the recorder or worker's lifetime
    setsid();
    const int input = open("/dev/null", O_RDONLY);
    if (input >= 0) {
      dup2(input, STDIN_FILENO);
      close(input);
    }
    process_detail::redirect_stdout_to_devnull();
    process_detail::redirect_stderr_to_file(redirect_file);
  });
}

ryx::Result<ExitStatus, std::error_code> wait_process(pid_t pid)
{
  int status = 0;
  while (waitpid(pid, &status, 0) == -1) {
    if (errno != EINTR) {
      return ryx::err(process_detail::last_error());
    }
  }

  if (WIFSIGNALED(status)) {
    return ryx::ok(ExitStatus{.code = 0, .signal = WTERMSIG(status)});
  }

  return ryx::ok(ExitStatus{.code = WEXITSTATUS(status), .signal = 0});
}

ryx::Result<ExitStatus, std::error_code> run_process_blocking(const std::vector<std::string>& argv)
{
  return process_detail::launch(argv, {}).and_then(wait_process);
}

} // namespace platform

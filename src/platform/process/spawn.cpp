#include "platform/process.hpp"
#include "platform/process/exec.hpp"

#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
// kill is declared by posix in signal.h.
// NOLINTNEXTLINE(hicpp-deprecated-headers, modernize-deprecated-headers)
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace platform {

yx::Result<pid_t> spawn_process_background(const std::vector<std::string>& argv,
                                           const std::string& redirect_file)
{
  if (argv.empty()) {
    return yx::fail(yx::ErrorCode::process, "cannot spawn empty command");
  }

  // The close-on-exec pipe distinguishes a successful exec from a failed fork child.
  std::array<int, 2> status_pipe{};
  if (pipe2(status_pipe.data(), O_CLOEXEC) != 0) {
    return yx::fail(yx::ErrorCode::process, "cannot create background exec pipe");
  }

  const pid_t pid = fork();
  if (pid < 0) {
    close(status_pipe[0]);
    close(status_pipe[1]);
    return yx::fail(yx::ErrorCode::process, "failed to fork process");
  }

  if (pid == 0) {
    close(status_pipe[0]);
    if (setsid() >= 0) {
      // A hotkey/terminal invocation must not own the recorder/worker's lifetime.
      const int input = open("/dev/null", O_RDONLY);
      if (input >= 0) {
        dup2(input, STDIN_FILENO);
        close(input);
      }
      process_detail::redirect_stdout_to_devnull();
      process_detail::redirect_stderr_to_file(redirect_file);
      auto process_args = process_detail::build_argv(argv);
      execvp(process_args[0], process_args.data());
    }
    const int error = errno;
    const auto ignored = write(status_pipe[1], &error, sizeof(error));
    (void)ignored;
    _exit(127);
  }

  close(status_pipe[1]);
  int error = 0;
  ssize_t count = 0;
  do {
    count = read(status_pipe[0], &error, sizeof(error));
  } while (count < 0 && errno == EINTR);
  close(status_pipe[0]);
  if (count != 0) {
    if (count < 0) {
      kill(pid, SIGKILL);
      error = EIO;
    }
    int status = 0;
    while (waitpid(pid, &status, 0) == -1 && errno == EINTR) {
    }
    return yx::fail(yx::ErrorCode::process,
                    "failed to start " + argv.front() + ": " + std::strerror(error));
  }
  return yx::ok(pid);
}

yx::Result<int> wait_process(pid_t pid)
{
  int status = 0;
  if (waitpid(pid, &status, 0) == -1) {
    return yx::fail(yx::ErrorCode::process,
                    "failed to wait for process: " + std::string(std::strerror(errno)));
  }

  return yx::ok(WIFEXITED(status) ? WEXITSTATUS(status) : -1);
}

yx::Result<bool> run_process_blocking(const std::vector<std::string>& argv)
{
  if (argv.empty()) {
    return yx::fail(yx::ErrorCode::process, "cannot run empty command");
  }

  const pid_t pid = fork();
  if (pid < 0) {
    return yx::fail(yx::ErrorCode::process, "failed to fork process");
  }

  if (pid == 0) {
    auto process_args = process_detail::build_argv(argv);
    execvp(process_args[0], process_args.data());
    _exit(127);
  }

  return wait_process(pid).transform([](int status) { return status == 0; });
}

} // namespace platform

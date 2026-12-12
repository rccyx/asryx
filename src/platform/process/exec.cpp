#include "platform/process/exec.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <iterator>
// kill is declared by posix in signal.h.
// NOLINTNEXTLINE(hicpp-deprecated-headers, modernize-deprecated-headers)
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace platform::process_detail {

namespace {

[[noreturn]] void _exec_child(const std::vector<std::string>& argv,
                              const std::function<void()>& prepare, int status_fd)
{
  if (prepare) {
    prepare();
  }
  auto process_args = build_argv(argv);
  execvp(process_args[0], process_args.data());
  const int error = errno;
  const auto ignored = write(status_fd, &error, sizeof(error));
  (void)ignored;
  _exit(127);
}

} // namespace

std::error_code last_error()
{
  return {errno, std::system_category()};
}

std::vector<char*> build_argv(const std::vector<std::string>& argv)
{
  std::vector<char*> c_argv;
  c_argv.reserve(argv.size() + 1);

  std::transform(argv.begin(), argv.end(), std::back_inserter(c_argv), [](const std::string& arg) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    return const_cast<char*>(arg.c_str());
  });

  c_argv.push_back(nullptr);
  return c_argv;
}

void redirect_stdout_to_devnull()
{
  const int dev_null = open("/dev/null", O_WRONLY);
  if (dev_null != -1) {
    dup2(dev_null, STDOUT_FILENO);
    close(dev_null);
  }
}

void redirect_stderr_to_file(const std::string& path)
{
  if (path.empty()) {
    return;
  }

  const int file_descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (file_descriptor != -1) {
    dup2(file_descriptor, STDERR_FILENO);
    close(file_descriptor);
  }
}

ryx::Result<void, std::error_code> close_fd(int fd)
{
  if (close(fd) == -1) {
    return ryx::err(last_error());
  }

  return ryx::ok();
}

ryx::Result<void, std::error_code> write_all(int fd, const std::string& input)
{
  const char* cursor = input.data();
  size_t remaining = input.size();

  while (remaining > 0) {
    const ssize_t written = write(fd, cursor, remaining);
    if (written == -1 && errno == EINTR) {
      continue;
    }

    if (written == -1) {
      return ryx::err(last_error());
    }

    if (written == 0) {
      return ryx::err(std::make_error_code(std::errc::io_error));
    }

    cursor += static_cast<size_t>(written);
    remaining -= static_cast<size_t>(written);
  }

  return ryx::ok();
}

ryx::Result<pid_t, std::error_code> launch(const std::vector<std::string>& argv,
                                           const std::function<void()>& prepare)
{
  if (argv.empty()) {
    return ryx::err(std::make_error_code(std::errc::invalid_argument));
  }

  // close-on-exec, so the parent reads end of file exactly when exec succeeded
  std::array<int, 2> status_pipe{};
  if (pipe2(status_pipe.data(), O_CLOEXEC) != 0) {
    return ryx::err(last_error());
  }

  const pid_t pid = fork();
  if (pid < 0) {
    const auto error = last_error();
    close(status_pipe[0]);
    close(status_pipe[1]);
    return ryx::err(error);
  }

  if (pid == 0) {
    close(status_pipe[0]);
    _exec_child(argv, prepare, status_pipe[1]);
  }

  close(status_pipe[1]);
  int error = 0;
  ssize_t count = 0;
  do {
    count = read(status_pipe[0], &error, sizeof(error));
  } while (count < 0 && errno == EINTR);
  close(status_pipe[0]);
  if (count == 0) {
    return ryx::ok(pid);
  }

  if (count < 0) {
    kill(pid, SIGKILL);
    error = EIO;
  }
  int status = 0;
  while (waitpid(pid, &status, 0) == -1 && errno == EINTR) {
  }
  return ryx::err(std::error_code(error, std::system_category()));
}

} // namespace platform::process_detail

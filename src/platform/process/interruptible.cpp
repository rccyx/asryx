#include "platform/descriptor.hpp"
#include "platform/process.hpp"
#include "platform/process/exec.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

namespace platform {
namespace {

using Clock = std::chrono::steady_clock;
using Result = ryx::Result<ExitStatus, std::error_code>;

struct Control
{
  const std::string& marker;
  std::chrono::milliseconds timeout;
  Clock::time_point started = Clock::now();

  std::error_code interrupted() const
  {
    std::error_code error;
    if (!marker.empty() && std::filesystem::exists(marker, error))
      return std::make_error_code(std::errc::operation_canceled);
    if (error)
      return error;
    if (timeout != std::chrono::milliseconds::max() && Clock::now() - started >= timeout)
      return std::make_error_code(std::errc::timed_out);
    return {};
  }
};

// The child starts a private session, so cancellation also stops shell descendants.
Result _terminate(pid_t child, std::error_code error)
{
  (void)kill(-child, SIGKILL);
  (void)kill(child, SIGKILL);
  int status = 0;
  (void)waitpid(child, &status, WNOHANG);
  return ryx::err(error);
}

std::error_code _write(int fd, const std::string& input, const Control& control)
{
  const auto flags = fcntl(fd, F_GETFL);
  if (flags == -1 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1)
    return process_detail::last_error();
  struct sigaction ignored{};
  struct sigaction previous{};
  ignored.sa_handler = SIG_IGN;
  sigemptyset(&ignored.sa_mask);
  if (sigaction(SIGPIPE, &ignored, &previous) == -1)
    return process_detail::last_error();
  std::error_code error;
  std::size_t offset = 0;
  while (offset < input.size() && !(error = control.interrupted())) {
    const auto amount = std::min<std::size_t>(4096, input.size() - offset);
    const auto written = write(fd, input.data() + offset, amount);
    if (written > 0) {
      offset += static_cast<std::size_t>(written);
      continue;
    }
    if (written == -1 && errno == EINTR)
      continue;
    if (written == -1 && errno == EAGAIN) {
      pollfd ready{.fd = fd, .events = POLLOUT, .revents = 0};
      if (poll(&ready, 1, 40) >= 0 || errno == EINTR)
        continue;
    }
    error = written == 0 ? std::make_error_code(std::errc::io_error) : process_detail::last_error();
    break;
  }
  if (sigaction(SIGPIPE, &previous, nullptr) == -1 && !error)
    error = process_detail::last_error();
  return error;
}

Result _wait(pid_t child, const Control& control)
{
  for (;;) {
    if (auto interrupted = control.interrupted(); interrupted)
      return _terminate(child, interrupted);
    int status = 0;
    const auto waited = waitpid(child, &status, WNOHANG);
    if (waited == child) {
      return ryx::ok(WIFSIGNALED(status) ? ExitStatus{.signal = WTERMSIG(status)}
                                         : ExitStatus{.code = WEXITSTATUS(status)});
    }
    if (waited == -1 && errno != EINTR)
      return ryx::err(process_detail::last_error());
    (void)poll(nullptr, 0, 40);
  }
}

} // namespace

Result run_process_with_stdin(const std::vector<std::string>& argv, const std::string& input,
                              const std::string& cancel_marker, std::chrono::milliseconds timeout)
{
  const Control control{.marker = cancel_marker, .timeout = timeout};
  if (auto interrupted = control.interrupted(); interrupted)
    return ryx::err(interrupted);
  std::array<int, 2> fds{};
  if (pipe2(fds.data(), O_CLOEXEC) == -1)
    return ryx::err(process_detail::last_error());
  Descriptor reader(fds[0]);
  Descriptor writer(fds[1]);
  auto child = process_detail::launch(argv, [&] {
    if (setsid() == -1 || dup2(reader.get(), STDIN_FILENO) == -1)
      _exit(126);
    (void)signal(SIGPIPE, SIG_DFL);
  });
  if (!child)
    return ryx::err(child.error());
  (void)reader.close_now();
  const auto error = _write(writer.get(), input, control);
  (void)writer.close_now();
  if (error)
    return _terminate(*child, error);
  return _wait(*child, control);
}

} // namespace platform

#include "platform/descriptor.hpp"
#include "platform/process.hpp"
#include "platform/process/exec.hpp"
#include "platform/result.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <poll.h>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>

namespace platform {
namespace {

using Clock = std::chrono::steady_clock;
using Step = ryx::Result<void, std::error_code>;
using Exit = ryx::Result<ExitStatus, std::error_code>;

constexpr int POLL_MS = 40;

struct Limit
{
  const std::string& cancel_marker;
  std::chrono::milliseconds timeout;
  Clock::time_point started = Clock::now();

  [[nodiscard]] Step check() const
  {
    std::error_code error;
    if (!cancel_marker.empty() && std::filesystem::exists(cancel_marker, error)) {
      return ryx::err(std::make_error_code(std::errc::operation_canceled));
    }
    if (error) {
      return ryx::err(error);
    }
    if (timeout != std::chrono::milliseconds::max() && Clock::now() - started >= timeout) {
      return ryx::err(std::make_error_code(std::errc::timed_out));
    }
    return ryx::ok();
  }
};

class SigpipeIgnored final
{
private:
  struct sigaction _previous{};

public:
  SigpipeIgnored()
  {
    struct sigaction ignored{};
    ignored.sa_handler = SIG_IGN;
    sigemptyset(&ignored.sa_mask);
    (void)sigaction(SIGPIPE, &ignored, &_previous);
  }
  SigpipeIgnored(const SigpipeIgnored&) = delete;
  SigpipeIgnored& operator=(const SigpipeIgnored&) = delete;
  SigpipeIgnored(SigpipeIgnored&&) = delete;
  SigpipeIgnored& operator=(SigpipeIgnored&&) = delete;
  ~SigpipeIgnored()
  {
    (void)sigaction(SIGPIPE, &_previous, nullptr);
  }
};

struct Input
{
  int fd;
  std::string_view text;
};

Step _feed(Input input, const Limit& limit)
{
  const SigpipeIgnored guard;
  while (!input.text.empty()) {
    if (auto allowed = limit.check(); !allowed) {
      return allowed;
    }
    const auto written = write(input.fd, input.text.data(), input.text.size());
    if (written > 0) {
      input.text.remove_prefix(static_cast<std::size_t>(written));
      continue;
    }
    if (written == 0) {
      return ryx::err(std::make_error_code(std::errc::io_error));
    }
    if (errno == EAGAIN) {
      pollfd ready{.fd = input.fd, .events = POLLOUT, .revents = 0};
      (void)poll(&ready, 1, POLL_MS);
    }
    else if (errno != EINTR) {
      return ryx::err(process_detail::last_error());
    }
  }
  return ryx::ok();
}

Exit _wait(pid_t child, const Limit& limit)
{
  for (;;) {
    if (auto allowed = limit.check(); !allowed) {
      return ryx::err(allowed.error());
    }
    int status = 0;
    const auto waited = waitpid(child, &status, WNOHANG);
    if (waited == child) {
      return ryx::ok(WIFSIGNALED(status) ? ExitStatus{.signal = WTERMSIG(status)}
                                         : ExitStatus{.code = WEXITSTATUS(status)});
    }
    if (waited == -1 && errno != EINTR) {
      return ryx::err(process_detail::last_error());
    }
    (void)poll(nullptr, 0, POLL_MS);
  }
}

// setsid gave the child its own group, so this also reaches what a shell spawned
Exit _kill_group(pid_t child, std::error_code cause)
{
  (void)kill(-child, SIGKILL);
  (void)waitpid(child, nullptr, WNOHANG);
  return ryx::err(cause);
}

} // namespace

ryx::Result<ExitStatus, std::error_code>
run_process_with_stdin(const std::vector<std::string>& argv, const std::string& input,
                       const std::string& cancel_marker, std::chrono::milliseconds timeout)
{
  const Limit limit{.cancel_marker = cancel_marker, .timeout = timeout};
  std::array<int, 2> fds{};
  return limit.check()
      .and_then([&] { return sys(pipe2(fds.data(), O_CLOEXEC)); })
      .and_then([&](int) {
        Descriptor reader(fds[0]);
        Descriptor writer(fds[1]);
        return sys(fcntl(writer.get(), F_SETFL, O_NONBLOCK))
            .and_then([&](int) {
              return process_detail::launch(argv, [&reader] {
                if (setsid() == -1 || dup2(reader.get(), STDIN_FILENO) == -1) {
                  _exit(126);
                }
                (void)signal(SIGPIPE, SIG_DFL);
              });
            })
            .and_then([&](pid_t child) {
              return reader.close_now()
                  .and_then([&] { return _feed({.fd = writer.get(), .text = input}, limit); })
                  .and_then([&] { return writer.close_now(); })
                  .and_then([&] { return _wait(child, limit); })
                  .or_else([child](std::error_code cause) { return _kill_group(child, cause); });
            });
      });
}

} // namespace platform

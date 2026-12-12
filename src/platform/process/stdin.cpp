#include "platform/process.hpp"
#include "platform/process/exec.hpp"
#include "platform/result.hpp"

#include <array>
#include <fcntl.h>
#include <unistd.h>

namespace platform {

namespace {

// a reader that quits early must surface as EPIPE from write, not kill asryx
ryx::Result<void, std::error_code> _feed(int write_fd, const std::string& input)
{
  struct sigaction ignored{};
  ignored.sa_handler = SIG_IGN;
  sigemptyset(&ignored.sa_mask);
  struct sigaction previous{};
  auto fed = sys(sigaction(SIGPIPE, &ignored, &previous)).and_then([&](int) {
    auto written = process_detail::write_all(write_fd, input);
    sigaction(SIGPIPE, &previous, nullptr);
    return written;
  });
  // the write failure is the primary one, the close failure only matters without it
  auto closed = process_detail::close_fd(write_fd);
  return fed.and_then([&closed] { return std::move(closed); });
}

} // namespace

ryx::Result<ExitStatus, std::error_code>
run_process_with_stdin(const std::vector<std::string>& argv, const std::string& input)
{
  std::array<int, 2> pipe_fds{};
  return sys(pipe2(pipe_fds.data(), O_CLOEXEC)).and_then([&](int) {
    const auto [read_fd, write_fd] = pipe_fds;
    auto pid = process_detail::launch(argv, [read_fd] {
      (void)signal(SIGPIPE, SIG_DFL);
      // dup2 drops close-on-exec from the copy, so the program keeps its stdin
      dup2(read_fd, STDIN_FILENO);
    });
    close(read_fd);
    if (!pid) {
      close(write_fd);
    }

    return pid.and_then([&](pid_t child) {
      // the child is always reaped, even when feeding it failed
      auto fed = _feed(write_fd, input);
      auto waited = wait_process(child);
      return fed.and_then([&waited] { return std::move(waited); });
    });
  });
}

} // namespace platform

#include "platform/descriptor.hpp"
#include "platform/process.hpp"
#include "platform/process/exec.hpp"
#include "platform/result.hpp"

#include <array>
#include <fcntl.h>
#include <ryx/ryx.hpp>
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
  using Result = ryx::Result<void, std::error_code>;
  const auto restore = [&] {
    return sys(sigaction(SIGPIPE, &previous, nullptr));
  };
  return ryx::run<"IgnoreSigpipeFailed">(
             [&] { return sys(sigaction(SIGPIPE, &ignored, &previous)); })
      .next<"StdinWriteFailed">([&](int) { return process_detail::write_all(write_fd, input); })
      .next<"RestoreSigpipeFailed">(restore)
      .match([](int) -> Result { return ryx::ok(); },
             ryx::on<"IgnoreSigpipeFailed">(
                 [](const auto& failure) -> Result { return ryx::err(failure.cause); }),
             ryx::on<"StdinWriteFailed">([&](const auto& failure) -> Result {
               (void)restore();
               return ryx::err(failure.cause);
             }),
             ryx::on<"RestoreSigpipeFailed">(
                 [](const auto& failure) -> Result { return ryx::err(failure.cause); }));
}

ryx::Result<ExitStatus, std::error_code> _feed_child(pid_t child, Descriptor& reader,
                                                     Descriptor& writer, const std::string& input)
{
  // close stdin before waiting, even if the child stopped reading early
  auto fed = reader.close_now().and_then([&] { return _feed(writer.get(), input); });
  auto closed = writer.close_now();
  auto waited = wait_process(child);
  return std::move(fed).and_then([&] { return std::move(closed); }).and_then([&] {
    return std::move(waited);
  });
}

} // namespace

ryx::Result<ExitStatus, std::error_code>
run_process_with_stdin(const std::vector<std::string>& argv, const std::string& input)
{
  std::array<int, 2> pipe_fds{};
  return sys(pipe2(pipe_fds.data(), O_CLOEXEC)).and_then([&](int) {
    const auto [read_fd, write_fd] = pipe_fds;
    Descriptor reader(read_fd);
    Descriptor writer(write_fd);
    return process_detail::launch(argv,
                                  [read_fd] {
                                    (void)signal(SIGPIPE, SIG_DFL);
                                    dup2(read_fd, STDIN_FILENO);
                                  })
        .and_then([&](pid_t child) { return _feed_child(child, reader, writer, input); });
  });
}

} // namespace platform

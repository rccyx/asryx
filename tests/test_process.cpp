#include "platform/process.hpp"
#include "tests/tests.hpp"

#include <chrono>
#include <cstddef>
#include <iostream>
#include <libassert/assert.hpp>
#include <string>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>

void run_test_process()
{
  ASSERT(platform::command_exists("sh"));
  ASSERT(!platform::command_exists("asryx-command-that-does-not-exist"));

  const auto exits_zero = platform::run_process_blocking({"sh", "-c", "exit 0"});
  ASSERT(exits_zero.has_value());
  ASSERT(platform::succeeded(*exits_zero).has_value());

  const auto exits_nonzero = platform::run_process_blocking({"sh", "-c", "exit 7"});
  ASSERT(exits_nonzero.has_value());
  ASSERT(exits_nonzero->code == 7);
  ASSERT(!platform::succeeded(*exits_nonzero).has_value());

  const auto killed = platform::run_process_blocking({"sh", "-c", "kill -9 $$"});
  ASSERT(killed.has_value());
  ASSERT(killed->signal == SIGKILL);

  const auto accepts_stdin =
      platform::run_process_with_stdin({"sh", "-c", "cat >/dev/null"}, "hello");
  ASSERT(accepts_stdin.has_value());
  ASSERT(accepts_stdin->code == 0);

  const auto stdin_nonzero = platform::run_process_with_stdin({"sh", "-c", "exit 7"}, "hello");
  ASSERT(stdin_nonzero.has_value());
  ASSERT(stdin_nonzero->code == 7);

  // the child stops reading early, so the write is what fails, as a broken pipe
  constexpr size_t UNREAD_INPUT_SIZE = 1024ULL * 1024ULL;
  const std::string unread_input(UNREAD_INPUT_SIZE, 'x');
  const auto stdin_closed =
      platform::run_process_with_stdin({"sh", "-c", "head -c 1 >/dev/null"}, unread_input);
  ASSERT(!stdin_closed.has_value());
  ASSERT(stdin_closed.error() == std::errc::broken_pipe);
  ASSERT(platform::is_process_running(getpid()));

  const auto blocked = platform::run_process_with_stdin({"sh", "-c", "sleep 30"}, unread_input, "",
                                                        std::chrono::milliseconds(100));
  ASSERT(!blocked);
  ASSERT(blocked.error() == std::errc::timed_out);

  // exec failing comes back through the status pipe as the real errno
  const auto missing = platform::spawn_process_background({"/does-not-exist/asryx"}, "");
  ASSERT(!missing.has_value());
  ASSERT(missing.error() == std::errc::no_such_file_or_directory);

  const auto child = platform::spawn_process_background({"sh", "-c", "exit 0"}, "");
  ASSERT(child.has_value());
  siginfo_t info{};
  ASSERT(waitid(P_PID, static_cast<id_t>(*child), &info, WEXITED | WNOWAIT) == 0);
  ASSERT(!platform::is_process_running(*child));
  const auto status = platform::wait_process(*child);
  ASSERT(status.has_value());
  ASSERT(status->code == 0);
  ASSERT(status->signal == 0);

  std::cout << "test_process passed\n";
}

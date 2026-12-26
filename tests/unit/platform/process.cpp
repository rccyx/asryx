#include "platform/process.hpp"

#include <chrono>
#include <libassert/assert.hpp>
#include <string>
#include <sys/wait.h>
#include <system_error>

namespace {

using platform::run_process_with_stdin;

void only_installed_commands_exist()
{
  ASSERT(platform::command_exists("sh"));
  ASSERT(!platform::command_exists("asryx-command-that-does-not-exist"));
}

void exit_code_is_reported()
{
  const auto status = platform::run_process_blocking({"sh", "-c", "exit 7"}).value();
  ASSERT(status.code == 7);
  ASSERT(!platform::succeeded(status));
}

void fatal_signal_is_reported()
{
  const auto killed = platform::run_process_blocking({"sh", "-c", "kill -9 $$"});
  ASSERT(killed);
  ASSERT(killed->signal == SIGKILL);
}

void missing_command_keeps_its_errno()
{
  const auto missing = platform::spawn_process_background({"/does-not-exist/asryx"});
  ASSERT(missing.error() == std::errc::no_such_file_or_directory);
}

void exited_child_is_not_running()
{
  const auto child = platform::spawn_process_background({"sh", "-c", "exit 0"}).value();
  siginfo_t info{};
  ASSERT(waitid(P_PID, static_cast<id_t>(child), &info, WEXITED | WNOWAIT) == 0);
  ASSERT(!platform::is_process_running(child));
  const auto exited = platform::wait_process(child);
  ASSERT(exited);
  ASSERT(exited->code == 0);
}

void input_past_the_pipe_buffer_arrives_whole()
{
  const std::string input(1024UZ * 1024UZ, 'x');
  const auto counted =
      run_process_with_stdin({"sh", "-c", "[ $(wc -c) -eq 1048576 ]"}, input).value();
  ASSERT(counted.code == 0);
}

void reader_that_quits_early_is_a_broken_pipe()
{
  const std::string input(1024UZ * 1024UZ, 'x');
  const auto closed = run_process_with_stdin({"sh", "-c", "head -c 1 >/dev/null"}, input);
  ASSERT(closed.error() == std::errc::broken_pipe);
}

void reader_that_never_reads_times_out()
{
  const std::string input(1024UZ * 1024UZ, 'x');
  const auto blocked =
      run_process_with_stdin({"sleep", "30"}, input, "", std::chrono::milliseconds(100));
  ASSERT(blocked.error() == std::errc::timed_out);
}

} // namespace

int main()
{
  only_installed_commands_exist();
  exit_code_is_reported();
  fatal_signal_is_reported();
  missing_command_keeps_its_errno();
  exited_child_is_not_running();
  input_past_the_pipe_buffer_arrives_whole();
  reader_that_quits_early_is_a_broken_pipe();
  reader_that_never_reads_times_out();
}

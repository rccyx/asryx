#include "engine/engine.hpp"

#include "constants/constants.hpp"
#include "runtime/context.hpp"

#include <csignal>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/types.h>
#include <unistd.h>

namespace engine {

ryx::Result<pid_t, std::error_code> start_recording(const std::string& wav_path,
                                                    const std::string& err_path)
{
  auto& state = runtime_test::state();
  ++state.start_calls;
  runtime_test::write_text(wav_path, "fake wav");
  runtime_test::write_text(err_path, "");
  state.last_started_pid = getpid();
  return ryx::ok(state.last_started_pid);
}

ryx::Result<int, std::error_code> stop_recording(pid_t pid)
{
  auto& state = runtime_test::state();
  ++state.stop_calls;
  // only the test process stands in for a recorder, so any other pid outlives the stop
  if (!state.stop_result || pid != getpid()) {
    return ryx::err(std::make_error_code(std::errc::timed_out));
  }
  return ryx::ok(SIGINT);
}

ryx::Result<int, std::error_code> prompt_tokens(const std::string& model_path,
                                                const std::string& prompt)
{
  (void)model_path;
  (void)prompt;
  return ryx::ok(runtime_test::state().prompt_tokens);
}

ryx::Result<Transcript, platform::FileFault> transcribe(const TranscriptionRequest& request)
{
  auto& state = runtime_test::state();
  ++state.transcribe_calls;
  state.last_cancel_marker_path = request.cancel_marker_path;

  std::ifstream state_file(runtime_test::runtime_file(std::string(constants::runtime::state_file)));
  std::string runtime_state;
  state_file >> runtime_state;
  state.saw_transcribing_state = runtime_state == constants::runtime::transcribing_state;

  if (state.cancel_during_transcribe) {
    runtime_test::write_text(request.cancel_marker_path, "cancel\n");
  }

  if (state.transcribe_error) {
    return ryx::err(
        platform::FileFault{.path = request.wav_path, .cause = *state.transcribe_error});
  }

  return ryx::ok(Transcript{.text = state.transcript, .reliable = state.transcript_reliable});
}

ryx::Result<std::vector<std::string>, std::string> clipboard_command()
{
  const auto& session = runtime_test::state().clipboard_session;
  if (session != "wayland") {
    return ryx::err(session);
  }
  return ryx::ok(std::vector<std::string>{"wl-copy"});
}

ryx::Result<platform::ExitStatus, std::error_code>
copy_to_clipboard(const std::vector<std::string>& command, const std::string& text,
                  const std::string& cancel_marker)
{
  (void)command;
  auto& state = runtime_test::state();
  ++state.clipboard_calls;
  state.copied_text = text;
  if (state.cancel_during_clipboard)
    runtime_test::write_text(cancel_marker, "");
  return ryx::ok(platform::ExitStatus{.code = state.clipboard_result ? 0 : 1, .signal = 0});
}

void notify(std::string_view message)
{
  auto& state = runtime_test::state();
  ++state.notification_calls;
  state.last_notification = message;
}

} // namespace engine

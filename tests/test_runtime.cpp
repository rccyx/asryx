#include "constants/constants.hpp"
#include "platform/process.hpp"
#include "runtime/context.hpp"
#include "runtime/runtime.hpp"
#include "runtime/session/storage.hpp"
#include "runtime/stream/stream.hpp"
#include "tests/tests.hpp"

#include <filesystem>
#include <iostream>
#include <libassert/assert.hpp>
#include <string>
#include <system_error>
#include <unistd.h>

using namespace runtime_test;

namespace {

void test_normal_toggle_flow()
{
  reset_runtime();

  ASSERT(runtime_status() == std::string(constants::runtime::idle_state));

  toggle_runtime();
  ASSERT(state().start_calls == 1);
  ASSERT(state().stop_calls == 0);
  ASSERT(read_recorded_pid() == getpid());
  ASSERT(std::filesystem::exists(runtime_file(std::string(constants::runtime::recorder_pid_file))));
  ASSERT(read_text(runtime_file(std::string(constants::runtime::state_file))) ==
         std::string(constants::runtime::recording_state) + "\n");
  ASSERT(runtime_status() == std::string(constants::runtime::recording_state));
  ASSERT(platform::is_process_running(read_recorded_pid()));
  assert_lock_released();

  ASSERT(runtime::stream::active(runtime_dir()));
  write_text(runtime_file("transcript.txt"), " transcript text ");
  write_text(runtime_file("stream.done"), "");
  toggle_runtime();
  ASSERT(state().stop_calls == 1);
  ASSERT(state().transcribe_calls == 0);
  ASSERT(state().clipboard_calls == 1);
  ASSERT(state().copied_text == std::string("transcript text"));
  ASSERT(state().last_notification == std::string(constants::notifications::transcription_copied));
  ASSERT(!runtime_payload_exists());
  assert_lock_released();
}

void test_recovers_dead_recording_pid()
{
  reset_runtime();
  write_recording_payload_for(dead_pid());
  write_text(runtime_file(std::string(constants::runtime::recorder_error_file)), "stale err");

  toggle_runtime();

  ASSERT(state().start_calls == 1);
  ASSERT(state().stop_calls == 0);
  ASSERT(read_recorded_pid() == getpid());
  ASSERT(read_text(runtime_file(std::string(constants::runtime::recorder_error_file))).empty());
  assert_lock_released();
}

void test_lock_state()
{
  reset_runtime();

  write_lock_pid(getpid());
  toggle_runtime();
  ASSERT(state().start_calls == 0);
  ASSERT(std::filesystem::exists(lock_dir()));
  delete_lock();

  write_lock_pid(dead_pid());
  toggle_runtime();
  ASSERT(state().start_calls == 1);
  ASSERT(read_recorded_pid() == getpid());
  assert_lock_released();
}

void test_status_from_runtime_state()
{
  reset_runtime();

  write_text(runtime_file(std::string(constants::runtime::state_file)),
             std::string(constants::runtime::recording_state) + "\n");
  ASSERT(runtime_status() == std::string(constants::runtime::idle_state));

  clean_runtime();
  write_text(runtime_file(std::string(constants::runtime::state_file)),
             std::string(constants::runtime::transcribing_state) + "\n");
  ASSERT(runtime_status() == std::string(constants::runtime::idle_state));

  write_lock_pid(getpid());
  ASSERT(runtime_status() == std::string(constants::runtime::transcribing_state));
  delete_lock();
}

void test_pipe_delivery()
{
  reset_runtime();
  reset_runtime_with_pipe("cat > " + pipe_output_path().string());
  write_recording_payload();

  toggle_runtime();

  ASSERT(state().copied_text == std::string("transcript text"));
  ASSERT(read_text(pipe_output_path()) == std::string("transcript text\n"));
  ASSERT(state().last_notification == std::string(constants::notifications::pipe_copied));
  ASSERT(state().start_calls == 0);
}

void test_empty_transcription_does_not_route()
{
  reset_runtime();
  reset_runtime_with_pipe("cat > " + pipe_output_path().string());
  state().transcript = " \n\t";
  write_recording_payload();

  toggle_runtime();

  ASSERT(state().clipboard_calls == 0);
  ASSERT(state().last_notification == std::string("no output"));
  ASSERT(!runtime_payload_exists());
  ASSERT(!std::filesystem::exists(pipe_output_path()));
}

void test_pipe_failure_keeps_clipboard_copy()
{
  reset_runtime();
  reset_runtime_with_pipe("sh -c 'cat > " + pipe_fail_marker_path().string() + "; exit 7'");
  write_recording_payload();

  toggle_runtime();

  ASSERT(state().copied_text == std::string("transcript text"));
  ASSERT(read_text(pipe_fail_marker_path()) == std::string("transcript text\n"));
  ASSERT(state().last_notification == std::string(constants::notifications::pipe_failed));
  const auto retained = retained_session();
  ASSERT(read_text(retained / "recording.wav") == "fake wav\n");
  ASSERT(read_text(retained / "transcript.txt") == "transcript text\n");
  ASSERT(!std::filesystem::exists(runtime_dir()));
  ASSERT(!runtime_payload_exists());
  assert_lock_released();
}

// the log names the failing step and keeps the file and errno underneath it
void test_runtime_failure_logs_the_failure_and_keeps_the_session()
{
  reset_runtime();
  state().transcribe_error = std::make_error_code(std::errc::illegal_byte_sequence);
  write_recording_payload();

  ASSERT(runtime::toggle() == platform::Exit::data);

  ASSERT(state().last_notification == "couldn't transcribe the recording");
  const auto log = read_text(retained_session() / std::string(constants::runtime::error_log_file));
  ASSERT(log.find("[RecordingUntranscribable]") != std::string::npos);
  ASSERT(log.find("recording.wav") != std::string::npos);
  ASSERT(log.find("EILSEQ") != std::string::npos);
  ASSERT(!runtime_payload_exists());
  assert_lock_released();
}

// regression: a recorder that outlived every signal used to count as a finished toggle
void test_recorder_that_wont_stop_fails_the_toggle()
{
  reset_runtime();
  state().stop_result = false;
  write_recording_payload();

  ASSERT(runtime::toggle() == platform::Exit::software);

  ASSERT(state().transcribe_calls == 0);
  ASSERT(state().last_notification == "the recorder didn't stop, the recording is kept");
  ASSERT(std::filesystem::exists(runtime_file(std::string(constants::runtime::recorder_wav_file))));
  const auto log = read_text(runtime_file(std::string(constants::runtime::error_log_file)));
  ASSERT(log.find("[RecorderUnstoppable]") != std::string::npos);
  assert_lock_released();
}

// regression: a lock that couldn't be taken used to exit 1 with nothing said
void test_unusable_lock_is_reported()
{
  reset_runtime();
  std::filesystem::create_directories(lock_dir());

  ASSERT(runtime::toggle() == platform::Exit::io);
  ASSERT(state().start_calls == 0);
  ASSERT(state().last_notification == "couldn't take the session lock");

  ASSERT(platform::safe_delete_directory(lock_dir()).has_value());
}

// an unreliable transcript isn't a failure, the recording is kept for another try
void test_unreliable_transcript_is_kept_and_delivered()
{
  reset_runtime();
  state().transcript_reliable = false;
  write_recording_payload();

  toggle_runtime();

  ASSERT(state().clipboard_calls == 1);
  ASSERT(state().copied_text == "transcript text");
  const auto retained = retained_session();
  ASSERT(state().last_notification ==
         "copied to clipboard, unreliable audio (see sessions/latest)");
  ASSERT(read_text(retained / "transcript.txt") == "transcript text\n");
  ASSERT(read_text(retained / "recording.wav") == "fake wav\n");
  assert_lock_released();
}

void test_missing_clipboard_keeps_the_transcript()
{
  reset_runtime();
  state().clipboard_session = "tty";
  write_recording_payload();

  ASSERT(runtime::toggle() == platform::Exit::unavailable);

  ASSERT(state().clipboard_calls == 0);
  const auto retained = retained_session();
  ASSERT(read_text(retained / "transcript.txt") == "transcript text\n");
  const auto log = read_text(retained / std::string(constants::runtime::error_log_file));
  ASSERT(log.find("[ClipboardUnavailable]") != std::string::npos);
  ASSERT(log.find("'tty'") != std::string::npos);
  assert_lock_released();
}

void test_cancel_recording()
{
  reset_runtime();

  cancel_runtime();
  ASSERT(state().stop_calls == 0);
  ASSERT(state().transcribe_calls == 0);
  ASSERT(state().notification_calls == 0);
  ASSERT(!runtime_payload_exists());
  ASSERT(!std::filesystem::exists(lock_dir()));

  write_recording_payload();
  cancel_runtime();
  cancel_runtime();

  ASSERT(state().stop_calls == 1);
  ASSERT(state().transcribe_calls == 0);
  ASSERT(state().notification_calls == 1);
  ASSERT(state().last_notification == std::string(constants::notifications::cancelled));
  ASSERT(!runtime_payload_exists());
  assert_lock_released();
}

void test_cancel_during_clipboard_skips_pipe()
{
  reset_runtime();
  reset_config("cat > " + pipe_output_path().string());
  write_recording_payload();
  state().cancel_during_clipboard = true;
  toggle_runtime();
  ASSERT(!std::filesystem::exists(pipe_output_path()));
  ASSERT(state().last_notification == constants::notifications::cancelled);
  ASSERT(!runtime_payload_exists());
}

void test_cancel_transcribing()
{
  reset_runtime();
  write_transcribing_lock();

  cancel_runtime();
  cancel_runtime();

  ASSERT(state().stop_calls == 0);
  ASSERT(state().transcribe_calls == 0);
  ASSERT(state().notification_calls == 0);
  ASSERT(std::filesystem::exists(cancel_marker_path()));
  ASSERT(std::filesystem::exists(lock_dir()));
  delete_lock();
}

void test_finished_session_is_latest_until_the_next_one_finishes()
{
  runtime_test::reset_runtime();
  const auto dir = runtime_test::runtime_dir();
  const auto latest = dir.parent_path() / "latest";
  for (const auto* audio : {"first", "second", "third"}) {
    runtime_test::write_text(dir / "recording.wav", audio);
    const auto kept = runtime::session::retain(dir);
    ASSERT(kept && *kept == latest);
    ASSERT(!std::filesystem::exists(dir));
    ASSERT(runtime_test::read_text(latest / "recording.wav") == std::string(audio) + "\n");
  }
  // both older ones finished in the same second, and neither is lost
  std::string archived;
  for (const auto& entry : std::filesystem::directory_iterator(dir.parent_path())) {
    if (entry.is_directory() && entry.path() != latest) {
      ASSERT(entry.path().filename().string().starts_with("20"));
      archived += runtime_test::read_text(entry.path() / "recording.wav");
    }
  }
  ASSERT(archived.contains("first") && archived.contains("second"));
}

} // namespace

void run_test_runtime()
{
  test_normal_toggle_flow();
  test_recovers_dead_recording_pid();
  test_lock_state();
  test_status_from_runtime_state();
  test_pipe_delivery();
  test_empty_transcription_does_not_route();
  test_pipe_failure_keeps_clipboard_copy();
  test_runtime_failure_logs_the_failure_and_keeps_the_session();
  test_recorder_that_wont_stop_fails_the_toggle();
  test_unusable_lock_is_reported();
  test_unreliable_transcript_is_kept_and_delivered();
  test_finished_session_is_latest_until_the_next_one_finishes();
  test_missing_clipboard_keeps_the_transcript();
  test_cancel_recording();
  test_cancel_transcribing();
  test_cancel_during_clipboard_skips_pipe();

  clean_runtime();
  std::cout << "test_runtime passed\n";
}

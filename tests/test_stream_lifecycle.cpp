#include "platform/fs.hpp"
#include "runtime/context.hpp"
#include "runtime/runtime.hpp"
#include "runtime/stream/stream.hpp"
#include "tests/tests.hpp"

#include <filesystem>
#include <iostream>
#include <libassert/assert.hpp>

namespace {

void _worker_failure_preserves_audio_and_never_retranscribes()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("stream.failed"), "decode failed");
  const auto result = runtime::toggle();
  ASSERT(!result.has_value());
  ASSERT(result.error().message == "rolling transcription failed: decode failed");
  ASSERT(runtime_test::state().stop_calls == 1);
  ASSERT(runtime_test::state().transcribe_calls == 0);
  ASSERT(runtime_test::state().clipboard_calls == 0);
  ASSERT(!runtime::stream::active(runtime_test::runtime_dir()));
  bool retained = false;
  for (const auto& entry : std::filesystem::directory_iterator(runtime_test::runtime_dir())) {
    if (entry.path().filename().string().starts_with("failed-") &&
        entry.path().extension() == ".wav")
    {
      ASSERT(runtime_test::read_text(entry.path()) == "fake wav\n");
      ASSERT(platform::safe_delete_file(entry.path()).has_value());
      retained = true;
    }
  }
  ASSERT(retained);
  runtime_test::assert_lock_released();
}

void _completed_worker_uses_existing_delivery()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("stream.txt"), " rolling transcript ");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().stop_calls == 1);
  ASSERT(runtime_test::state().transcribe_calls == 0);
  ASSERT(runtime_test::state().copied_text == "rolling transcript");
  ASSERT(!runtime::stream::active(runtime_test::runtime_dir()));
  runtime_test::assert_lock_released();
}

void _interrupted_session_delivers_instead_of_starting_a_new_recording()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload_for(runtime_test::dead_pid());
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("stream.txt"), " captured prefix ");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
  ASSERT(runtime_test::runtime_status() == "recording");

  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().start_calls == 0);
  ASSERT(runtime_test::state().stop_calls == 0);
  ASSERT(runtime_test::state().transcribe_calls == 0);
  ASSERT(runtime_test::state().clipboard_calls == 1);
  ASSERT(runtime_test::state().copied_text == "captured prefix");
  ASSERT(runtime_test::runtime_status() == "idle");
  ASSERT(!runtime::stream::active(runtime_test::runtime_dir()));
  bool wav = false;
  bool text = false;
  for (const auto& entry : std::filesystem::directory_iterator(runtime_test::runtime_dir())) {
    if (!entry.path().filename().string().starts_with("interrupted-")) {
      continue;
    }
    if (entry.path().extension() == ".wav") {
      ASSERT(runtime_test::read_text(entry.path()) == "fake wav\n");
      wav = true;
    }
    if (entry.path().extension() == ".txt") {
      ASSERT(runtime_test::read_text(entry.path()) == "captured prefix\n");
      text = true;
    }
    ASSERT(platform::safe_delete_file(entry.path()).has_value());
  }
  ASSERT(wav && text);
  runtime_test::assert_lock_released();
}

void _backup_pid_allows_normal_stop_when_primary_pid_is_missing()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()) + "\n" +
                               std::to_string(runtime_test::read_recorded_pid()) + "\n");
  ASSERT(platform::safe_delete_file(runtime_test::runtime_file("rec.pid")).has_value());
  runtime_test::write_text(runtime_test::runtime_file("stream.txt"), " complete ");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
  ASSERT(runtime_test::runtime_status() == "recording");
  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().stop_calls == 1);
  ASSERT(runtime_test::state().copied_text == "complete");
  ASSERT(runtime_test::state().transcribe_calls == 0);
  ASSERT(runtime_test::runtime_status() == "idle");
}

void _cancel_interrupted_session_discards_without_delivering()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload_for(runtime_test::dead_pid());
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("stream.txt"), " captured ");
  runtime_test::cancel_runtime();
  ASSERT(runtime_test::state().start_calls == 0);
  ASSERT(runtime_test::state().stop_calls == 0);
  ASSERT(runtime_test::state().clipboard_calls == 0);
  ASSERT(runtime_test::runtime_status() == "idle");
  ASSERT(!runtime::stream::active(runtime_test::runtime_dir()));
}

void _cancel_rolling_recording_never_delivers()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::cancel_runtime();
  ASSERT(runtime_test::state().stop_calls == 1);
  ASSERT(runtime_test::state().clipboard_calls == 0);
  ASSERT(runtime_test::state().transcribe_calls == 0);
  ASSERT(!runtime::stream::active(runtime_test::runtime_dir()));
}

} // namespace

void run_test_stream_lifecycle()
{
  _worker_failure_preserves_audio_and_never_retranscribes();
  _completed_worker_uses_existing_delivery();
  _interrupted_session_delivers_instead_of_starting_a_new_recording();
  _backup_pid_allows_normal_stop_when_primary_pid_is_missing();
  _cancel_interrupted_session_discards_without_delivering();
  _cancel_rolling_recording_never_delivers();
  runtime_test::clean_runtime();
  std::cout << "test_stream_lifecycle passed\n";
}

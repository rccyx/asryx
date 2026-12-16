#include "constants/constants.hpp"
#include "platform/fs.hpp"
#include "platform/process.hpp"
#include "runtime/context.hpp"
#include "runtime/runtime.hpp"
#include "runtime/stream/stream.hpp"
#include "tests/tests.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <libassert/assert.hpp>

namespace {

void _worker_failure_preserves_prefix_when_batch_fails()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("stream.failed"), "decode failed");
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), "captured prefix");
  runtime_test::state().transcribe_error = std::make_error_code(std::errc::io_error);
  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().stop_calls == 1);
  ASSERT(runtime_test::state().transcribe_calls == 1);
  ASSERT(runtime_test::state().clipboard_calls == 1);
  ASSERT(runtime_test::state().copied_text == "captured prefix");
  ASSERT(!runtime::stream::active(runtime_test::runtime_dir()));
  const auto retained = runtime_test::retained_session();
  ASSERT(runtime_test::read_text(retained / "recording.wav") == "fake wav\n");
  ASSERT(runtime_test::state().last_notification ==
         "unreliable, copied to clipboard (@see " + retained.filename().string() + ").");
  const auto log = runtime_test::read_text(retained / "error.log");
  ASSERT(log.find("[RollingFailed]") != std::string::npos);
  ASSERT(log.find("decode failed") != std::string::npos);
  runtime_test::assert_lock_released();
}

void _snapshot_survives_config_change()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("session.conf"), "pipe_to=\n");
  runtime_test::reset_config("cat > " + runtime_test::pipe_output_path().string());
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), "complete");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().copied_text == "complete");
  ASSERT(!std::filesystem::exists(runtime_test::pipe_output_path()));
}

void _completed_worker_uses_existing_delivery()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), " rolling transcript ");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().stop_calls == 1);
  ASSERT(runtime_test::state().transcribe_calls == 0);
  ASSERT(runtime_test::state().copied_text == "rolling transcript");
  ASSERT(runtime_test::state().notification_calls == 1);
  ASSERT(runtime_test::state().last_notification == constants::notifications::transcription_copied);
  ASSERT(!std::filesystem::exists(runtime_test::runtime_dir()));
  ASSERT(!runtime::stream::active(runtime_test::runtime_dir()));
  const auto retained = runtime_test::retained_session();
  ASSERT(runtime_test::read_text(retained / "recording.wav") == "fake wav\n");
  runtime_test::assert_lock_released();
}

void _interrupted_session_delivers_instead_of_starting_a_new_recording()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload_for(runtime_test::dead_pid());
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), " captured prefix ");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
  ASSERT(runtime_test::runtime_status() == "recording");

  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().start_calls == 0);
  ASSERT(runtime_test::state().stop_calls == 0);
  ASSERT(runtime_test::state().transcribe_calls == 0);
  ASSERT(runtime_test::state().clipboard_calls == 1);
  ASSERT(runtime_test::state().copied_text == "captured prefix");
  ASSERT(runtime_test::state().notification_calls == 1);
  ASSERT(runtime_test::state().last_notification ==
         "unreliable, copied to clipboard (@see " +
             runtime_test::retained_session().filename().string() + ").");
  ASSERT(runtime_test::runtime_status() == "idle");
  ASSERT(!runtime::stream::active(runtime_test::runtime_dir()));
  const auto retained = runtime_test::retained_session();
  ASSERT(runtime_test::read_text(retained / "recording.wav") == "fake wav\n");
  ASSERT(runtime_test::read_text(retained / "transcript.txt") == " captured prefix \n");
  runtime_test::assert_lock_released();
}

void _backup_pid_allows_normal_stop_when_primary_pid_is_missing()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(
      runtime_test::runtime_file("stream.pid"),
      std::to_string(runtime_test::dead_pid()) + "\n" +
          platform::process_identity(runtime_test::read_recorded_pid()).value() + "\n");
  ASSERT(platform::safe_delete_file(runtime_test::runtime_file("rec.pid")).has_value());
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), " complete ");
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
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), " captured ");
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

void _clipboard_failure_retains_recording_and_transcript()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), "complete");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
  runtime_test::state().clipboard_result = false;
  ASSERT(runtime::toggle() == platform::Exit::unavailable);
  ASSERT(runtime_test::state().last_notification ==
         "the clipboard tool failed, the transcript wasn't copied");
  const auto saved = runtime_test::retained_session();
  ASSERT(runtime_test::read_text(saved / "recording.wav") == "fake wav\n");
  ASSERT(runtime_test::read_text(saved / "transcript.txt") == "complete\n");
  ASSERT(!std::filesystem::exists(runtime_test::runtime_dir()));
  runtime_test::assert_lock_released();
}

void _empty_rolling_result_retains_clean_silence()
{
  runtime_test::reset_runtime();
  for (int i = 0; i < 4; ++i) {
    runtime_test::write_recording_payload();
    runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                             std::to_string(runtime_test::dead_pid()));
    runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), " \t");
    runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
    runtime_test::toggle_runtime();
    ASSERT(runtime_test::state().clipboard_calls == 0);
    ASSERT(runtime_test::state().last_notification == "no output");
    ASSERT(!std::filesystem::exists(runtime_test::runtime_dir()));
    const auto archives = std::ranges::count_if(
        std::filesystem::directory_iterator(runtime_test::runtime_dir().parent_path()),
        [](const std::filesystem::directory_entry& entry) { return entry.is_directory(); });
    ASSERT(archives == i + 1);
    runtime_test::assert_lock_released();
  }
}

void _empty_result_with_warning_retains_audio()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), "");
  runtime_test::write_text(runtime_test::runtime_file("stream.warning"),
                           "speech detected but no words recovered");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().clipboard_calls == 0);
  const auto saved = runtime_test::retained_session();
  ASSERT(runtime_test::state().last_notification ==
         "transcription failed (@see " + saved.filename().string() + ").");
  ASSERT(runtime_test::read_text(saved / "recording.wav") == "fake wav\n");
  ASSERT(runtime_test::read_text(saved / "error.log").find("no words recovered") !=
         std::string::npos);
  ASSERT(!std::filesystem::exists(runtime_test::runtime_dir()));
  runtime_test::assert_lock_released();
}

void _warning_delivers_partial_text_but_retains_audio()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), " captured prefix ");
  runtime_test::write_text(runtime_test::runtime_file("stream.warning"),
                           "speech detected but no words recovered");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().copied_text == "captured prefix");
  ASSERT(runtime_test::state().notification_calls == 1);
  ASSERT(runtime_test::state().last_notification ==
         "unreliable, copied to clipboard (@see " +
             runtime_test::retained_session().filename().string() + ").");
  const auto saved = runtime_test::retained_session();
  ASSERT(runtime_test::read_text(saved / "recording.wav") == "fake wav\n");
  ASSERT(runtime_test::read_text(saved / "error.log").find("no words recovered") !=
         std::string::npos);
  ASSERT(!std::filesystem::exists(runtime_test::runtime_dir()));
}

void _punctuation_from_worker_is_copied_with_warning()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), ",");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().clipboard_calls == 1);
  ASSERT(runtime_test::state().copied_text == ",");
  const auto retained = runtime_test::retained_session();
  ASSERT(runtime_test::state().last_notification ==
         "unreliable, copied to clipboard (@see " + retained.filename().string() + ").");
  ASSERT(runtime_test::read_text(retained / "recording.wav") == "fake wav\n");
}

void _uncorroborated_words_are_kept_for_review()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), " you");
  runtime_test::write_text(runtime_test::runtime_file("stream.warning"), "no corroborating speech");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "review");
  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().clipboard_calls == 1);
  ASSERT(runtime_test::state().copied_text == "you");
  ASSERT(runtime_test::state().last_notification ==
         "unreliable, copied to clipboard (@see " +
             runtime_test::retained_session().filename().string() + ").");
  ASSERT(runtime_test::read_text(runtime_test::retained_session() / "transcript.txt") == " you\n");
}

void _unresolved_transcript_is_never_piped()
{
  runtime_test::reset_runtime();
  runtime_test::reset_config("cat > " + runtime_test::pipe_output_path().string());
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("stream.pid"),
                           std::to_string(runtime_test::dead_pid()));
  runtime_test::write_text(runtime_test::runtime_file("transcript.txt"), " accepted prefix");
  runtime_test::write_text(runtime_test::runtime_file("unresolved.tsv"), "0\t16000\tsparse\t0\t5");
  runtime_test::write_text(runtime_test::runtime_file("stream.done"), "");
  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().copied_text == "accepted prefix");
  ASSERT(!std::filesystem::exists(runtime_test::pipe_output_path()));
  ASSERT(runtime_test::state().last_notification ==
         "unreliable, copied to clipboard (@see " +
             runtime_test::retained_session().filename().string() + ").");
}

void _prior_boot_session_is_preserved_and_only_expired_archives_are_deleted()
{
  runtime_test::reset_runtime();
  runtime_test::write_recording_payload();
  runtime_test::write_text(runtime_test::runtime_file("boot"), "previous-boot");
  const auto sessions = runtime_test::runtime_dir().parent_path();
  const auto expired = sessions / "2025-01-01_01-02-03";
  const auto recent = sessions / "2025-01-02_01-02-03";
  const auto unrelated = sessions / "keep";
  const auto now = std::filesystem::file_time_type::clock::now();
  for (const auto& path : {expired, recent, unrelated}) {
    runtime_test::write_text(path / "recording.wav", "old audio");
    std::filesystem::last_write_time(path, now - std::chrono::days(11));
  }
  std::filesystem::last_write_time(recent, now - std::chrono::days(9));
  ASSERT(runtime_test::runtime_status() == "idle");
  runtime_test::toggle_runtime();
  ASSERT(runtime_test::state().start_calls == 1);
  ASSERT(runtime_test::state().stop_calls == 0);
  ASSERT(!std::filesystem::exists(expired));
  ASSERT(std::filesystem::exists(recent));
  ASSERT(std::filesystem::exists(unrelated));
  bool found = false;
  for (const auto& entry : std::filesystem::directory_iterator(sessions)) {
    if (entry.is_directory() && entry.path() != runtime_test::runtime_dir() &&
        entry.path() != recent && entry.path() != unrelated)
    {
      ASSERT(runtime_test::read_text(entry.path() / "recording.wav") == "fake wav\n");
      ASSERT(runtime_test::read_text(entry.path() / "boot") == "previous-boot\n");
      found = true;
    }
  }
  ASSERT(found);
  runtime_test::assert_lock_released();
}

} // namespace

void run_test_stream_lifecycle()
{
  _worker_failure_preserves_prefix_when_batch_fails();
  _snapshot_survives_config_change();
  _completed_worker_uses_existing_delivery();
  _interrupted_session_delivers_instead_of_starting_a_new_recording();
  _backup_pid_allows_normal_stop_when_primary_pid_is_missing();
  _cancel_interrupted_session_discards_without_delivering();
  _cancel_rolling_recording_never_delivers();
  _clipboard_failure_retains_recording_and_transcript();
  _empty_rolling_result_retains_clean_silence();
  _empty_result_with_warning_retains_audio();
  _warning_delivers_partial_text_but_retains_audio();
  _punctuation_from_worker_is_copied_with_warning();
  _uncorroborated_words_are_kept_for_review();
  _unresolved_transcript_is_never_piped();
  _prior_boot_session_is_preserved_and_only_expired_archives_are_deleted();
  runtime_test::clean_runtime();
  std::cout << "test_stream_lifecycle passed\n";
}

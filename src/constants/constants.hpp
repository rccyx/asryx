#ifndef ASRYX_CONSTANTS_CONSTANTS_HPP
#define ASRYX_CONSTANTS_CONSTANTS_HPP

#include <filesystem>
#include <string_view>
#include <vector>

namespace constants {

inline constexpr std::string_view app_name = "asryx";

namespace config {

inline constexpr std::string_view file_name = ".config/osyx/asryx/config.conf";
inline constexpr std::string_view model_key = "model";
inline constexpr std::string_view language_key = "language";
inline constexpr std::string_view pipe_to_key = "pipe_to";
inline constexpr std::string_view prompt_key = "prompt";
inline constexpr std::string_view default_model = "base.en";
inline constexpr std::string_view default_language = "auto";
inline constexpr std::string_view auto_language = "auto";
inline constexpr std::string_view english_language = "en";

} // namespace config

namespace runtime {

inline constexpr std::string_view state_dir_rel = ".local/state/osyx/asryx";
inline constexpr std::string_view lock_dir_name = "lock";
inline constexpr std::string_view recorder_pid_file = "rec.pid";
inline constexpr std::string_view recorder_wav_file = "recording.wav";
inline constexpr std::string_view recorder_error_file = "rec.err";
inline constexpr std::string_view error_log_file = "error.log";
inline constexpr std::string_view cancel_marker_file = "cancel";
inline constexpr std::string_view state_file = "state";
inline constexpr std::string_view idle_state = "idle";
inline constexpr std::string_view recording_state = "recording";
inline constexpr std::string_view transcribing_state = "transcribing";

} // namespace runtime

namespace notifications {

inline constexpr std::string_view transcription_copied = "transcription copied to clipboard.";
inline constexpr std::string_view pipe_copied = "piped and copied to clipboard.";
inline constexpr std::string_view pipe_failed = "copied to clipboard (pipe failed).";
inline constexpr std::string_view unreliable = "copied to clipboard, unreliable audio";
inline constexpr std::string_view see_latest = " (see sessions/latest)";
inline constexpr std::string_view cancelled = "cancelled";
inline constexpr std::string_view cancelling = "cancelling…";
inline constexpr std::string_view clipboard_failed = "clipboard failed";
inline constexpr std::string_view pipe_target_failed = "pipe target failed";
inline constexpr std::string_view recorder_failed = "recorder failed";
inline constexpr std::string_view transcription_failed = "transcription failed";
inline constexpr std::string_view audio_read_failed = "could not read audio file";
inline constexpr std::string_view audio_parse_failed = "could not parse audio file";
inline constexpr std::string_view runtime_failed = "runtime failed";

} // namespace notifications

namespace paths {

inline constexpr std::string_view local_bin_dir_rel = ".local/bin";
inline constexpr std::string_view asryx_bin_rel = ".local/bin/asryx";
inline constexpr std::string_view data_dir_rel = ".local/share/osyx/asryx";
inline constexpr std::string_view models_dir_rel = ".local/share/osyx/asryx/models";
inline constexpr std::string_view whisper_checkout_rel = ".local/share/osyx/asryx/deps/whisper.cpp";
inline constexpr std::string_view VAD_MODEL_FILE = "ggml-silero-v6.2.0.bin";

inline std::filesystem::path config_path(const std::filesystem::path& home)
{
  return home / std::string(config::file_name);
}

inline std::filesystem::path asryx_bin_path(const std::filesystem::path& home)
{
  return home / std::string(asryx_bin_rel);
}

inline std::filesystem::path data_dir(const std::filesystem::path& home)
{
  return home / std::string(data_dir_rel);
}

inline std::vector<std::filesystem::path> owned_home_paths(const std::filesystem::path& home)
{
  return {asryx_bin_path(home), data_dir(home), config_path(home), home / runtime::state_dir_rel};
}

} // namespace paths

} // namespace constants

#endif // ASRYX_CONSTANTS_CONSTANTS_HPP

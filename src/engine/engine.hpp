#ifndef ASRYX_ENGINE_ENGINE_HPP
#define ASRYX_ENGINE_ENGINE_HPP

#include "platform/fs.hpp"
#include "platform/process.hpp"

#include <ryx/result.hpp>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <system_error>
#include <vector>

namespace engine {

// whisper's decoder context holds at most this many prompt tokens
inline constexpr int MAX_PROMPT_TOKENS = 224;

struct TranscriptionRequest
{
  std::string model_path;
  std::string vad_model_path;
  std::string wav_path;
  std::string language;
  std::string prompt;
  std::string cancel_marker_path;
};

// whisper failing to decode, or decoding text the checks can't trust, leaves an
// unreliable transcript. the recording is still there to retry, so it isn't a failure
struct Transcript
{
  std::string text;
  bool reliable = true;
};

// a missing pw-record and arecord fails as ENOENT from exec
ryx::Result<pid_t, std::error_code> start_recording(const std::string& wav_path,
                                                    const std::string& err_path);
// fails with timed_out when the recorder outlives SIGKILL
ryx::Result<int, std::error_code> stop_recording(pid_t pid);
ryx::Result<int, std::error_code> prompt_tokens(const std::string& model_path,
                                                const std::string& prompt);
ryx::Result<Transcript, platform::FileFault> transcribe(const TranscriptionRequest& request);
// fails with XDG_SESSION_TYPE's value when it isn't wayland or x11
ryx::Result<std::vector<std::string>, std::string> clipboard_command();
ryx::Result<platform::ExitStatus, std::error_code>
copy_to_clipboard(const std::vector<std::string>& command, const std::string& text,
                  const std::string& cancel_marker = "");
// best effort: a desktop without notify-send just shows no popup, and a popup
// failing never changes what the command did
void notify(std::string_view message);

} // namespace engine

#endif // ASRYX_ENGINE_ENGINE_HPP

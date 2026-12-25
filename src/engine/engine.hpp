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

struct Transcript
{
  std::string text;
  bool reliable = true;
};

ryx::Result<pid_t, std::error_code> start_recording(const std::string& wav_path,
                                                    const std::string& err_path);
ryx::Result<int, std::error_code> stop_recording(pid_t pid);
ryx::Result<int, std::error_code> prompt_tokens(const std::string& model_path,
                                                const std::string& prompt);
ryx::Result<Transcript, platform::FileFault> transcribe(const TranscriptionRequest& request);
ryx::Result<std::vector<std::string>, std::string> clipboard_command();
ryx::Result<platform::ExitStatus, std::error_code>
copy_to_clipboard(const std::vector<std::string>& command, const std::string& text,
                  const std::string& cancel_marker = "");
void notify(std::string_view message);

} // namespace engine

#endif // ASRYX_ENGINE_ENGINE_HPP

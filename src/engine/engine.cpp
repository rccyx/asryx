#include "engine/engine.hpp"

#include "engine/recorder/recorder.hpp"
#include "engine/transcription/transcription.hpp"

#include <string>

namespace engine {

ryx::Result<pid_t, std::error_code> start_recording(const std::string& wav_path,
                                                    const std::string& err_path)
{
  return recorder::start(wav_path, err_path);
}

ryx::Result<void, std::error_code> stop_recording(pid_t pid)
{
  return recorder::stop(pid);
}

ryx::Result<int, std::error_code> prompt_tokens(const std::string& model_path,
                                                const std::string& prompt)
{
  return transcription::prompt_tokens(model_path, prompt);
}

ryx::Result<Transcript, platform::FileFault> transcribe(const TranscriptionRequest& request)
{
  return transcription::run(request);
}

} // namespace engine

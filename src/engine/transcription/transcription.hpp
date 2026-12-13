#ifndef ASRYX_ENGINE_TRANSCRIPTION_HPP
#define ASRYX_ENGINE_TRANSCRIPTION_HPP

#include "engine/engine.hpp"

#include <span>
#include <string>

namespace engine::transcription {

namespace whisper {
class Context;
struct TranscribeInput;
} // namespace whisper

whisper::TranscribeInput batch_input(whisper::Context& context, TranscriptionRequest& request);
Transcript decode_buffer(whisper::Context& context, TranscriptionRequest& request,
                         std::span<const float> samples, double speech_seconds);
ryx::Result<int, std::error_code> prompt_tokens(const std::string& model_path,
                                                const std::string& prompt);
ryx::Result<Transcript, platform::FileFault> run(const TranscriptionRequest& request);

} // namespace engine::transcription

#endif // ASRYX_ENGINE_TRANSCRIPTION_HPP

#ifndef ASRYX_ENGINE_TRANSCRIPTION_HPP
#define ASRYX_ENGINE_TRANSCRIPTION_HPP

#include "engine/engine.hpp"

#include <span>
#include <string>

namespace engine::transcription {

namespace whisper {
class Context;
} // namespace whisper

yx::Result<std::string> decode_buffer(whisper::Context& context, TranscriptionRequest& request,
                                      std::span<const float> samples, double speech_seconds);

yx::Result<void> validate_prompt(const std::string& model_path, const std::string& prompt);
yx::Result<std::string> run(const TranscriptionRequest& request);

} // namespace engine::transcription

#endif // ASRYX_ENGINE_TRANSCRIPTION_HPP

#ifndef ASRYX_ENGINE_TRANSCRIPTION_VAD_SPEECH_HPP
#define ASRYX_ENGINE_TRANSCRIPTION_VAD_SPEECH_HPP

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace engine::transcription::vad {

struct Interval
{
  std::uint64_t begin;
  std::uint64_t end;
};

std::size_t content_units(std::string_view text);
bool looks_suspicious(const std::string& text, double vad_speech_s);
bool retry_is_better(const std::string& primary, const std::string& retry, double vad_speech_s);

} // namespace engine::transcription::vad

#endif // ASRYX_ENGINE_TRANSCRIPTION_VAD_SPEECH_HPP

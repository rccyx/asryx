#ifndef ASRYX_ENGINE_AUDIO_PCM_HPP
#define ASRYX_ENGINE_AUDIO_PCM_HPP

#include "engine/audio/wav/wav.hpp"

#include <ryx/result.hpp>
#include <string>
#include <system_error>
#include <vector>

namespace engine::audio {

ryx::Result<std::vector<float>, std::error_code> decode_pcm16(const WavSampleData& data);

} // namespace engine::audio

#endif // ASRYX_ENGINE_AUDIO_PCM_HPP

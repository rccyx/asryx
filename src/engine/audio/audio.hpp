#ifndef ASRYX_ENGINE_AUDIO_HPP
#define ASRYX_ENGINE_AUDIO_HPP

#include <ryx/result.hpp>
#include <string>
#include <system_error>
#include <vector>

namespace engine::audio {

ryx::Result<std::vector<float>, std::error_code> read_pcm16_wav(const std::string& path);

} // namespace engine::audio

#endif // ASRYX_ENGINE_AUDIO_HPP

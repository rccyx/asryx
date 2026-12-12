#ifndef ASRYX_ENGINE_AUDIO_FILE_HPP
#define ASRYX_ENGINE_AUDIO_FILE_HPP

#include <cstdint>
#include <ryx/result.hpp>
#include <string>
#include <system_error>
#include <vector>

namespace engine::audio {

ryx::Result<std::vector<std::uint8_t>, std::error_code> read_audio_file(const std::string& path);

} // namespace engine::audio

#endif // ASRYX_ENGINE_AUDIO_FILE_HPP

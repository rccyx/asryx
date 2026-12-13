#ifndef ASRYX_ENGINE_AUDIO_FILE_HPP
#define ASRYX_ENGINE_AUDIO_FILE_HPP

#include <cstdint>
#include <ryx/ryx.hpp>
#include <string>
#include <sys/types.h>
#include <system_error>
#include <vector>

namespace engine::audio {

ryx::Result<int, std::error_code> open_wav(const std::string& path);
ryx::Result<off_t, std::error_code> wav_size(int fd);
ryx::Result<std::size_t, std::error_code> validate_wav_size(off_t size);
ryx::Result<std::vector<std::uint8_t>, std::error_code> read_wav_bytes(int fd, std::size_t size);

} // namespace engine::audio

#endif // ASRYX_ENGINE_AUDIO_FILE_HPP

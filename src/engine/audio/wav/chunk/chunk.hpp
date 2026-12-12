#ifndef ASRYX_ENGINE_AUDIO_WAV_CHUNK_HPP
#define ASRYX_ENGINE_AUDIO_WAV_CHUNK_HPP

#include "engine/audio/wav/format/format.hpp"
#include "engine/audio/wav/wav.hpp"

#include <cstddef>
#include <cstdint>
#include <ryx/result.hpp>
#include <string>
#include <system_error>
#include <vector>

namespace engine::audio {

struct WavChunks
{
  WavFormat format;
  WavSampleData sample_data;
};

ryx::Result<WavChunks, std::error_code> read_wav_chunks(const std::vector<std::uint8_t>& bytes,
                                                        size_t riff_end);

} // namespace engine::audio

#endif // ASRYX_ENGINE_AUDIO_WAV_CHUNK_HPP

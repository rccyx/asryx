#include "engine/audio/wav/wav.hpp"

#include "engine/audio/wav/chunk/chunk.hpp"
#include "engine/audio/wav/format/format.hpp"
#include "engine/audio/wav/riff/riff.hpp"

namespace engine::audio {

ryx::Result<WavSampleData, std::error_code> parse_pcm16_wav(const std::vector<std::uint8_t>& bytes)
{
  return validate_riff_wave(bytes)
      .and_then([&](std::size_t end) { return read_wav_chunks(bytes, end); })
      .and_then([](const WavChunks& chunks) {
        return validate_wav_format(chunks.format).transform([&] { return chunks.sample_data; });
      });
}

} // namespace engine::audio

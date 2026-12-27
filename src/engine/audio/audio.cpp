#include "engine/audio/audio.hpp"

#include "engine/audio/wav/format/format.hpp"

namespace engine::audio {

ryx::Result<WavSampleData, std::error_code> pcm_data(const WavChunks& chunks)
{
  return validate_wav_format(chunks.format).transform([&] { return chunks.sample_data; });
}

} // namespace engine::audio

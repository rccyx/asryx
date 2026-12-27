#include "engine/audio/wav/wav.hpp"

#include "engine/audio/wav/chunk/chunk.hpp"

namespace engine::audio {

ryx::Result<WavChunks, std::error_code> validate_sample_data(const WavChunks& chunks)
{
  if (chunks.format.block_align == 0) {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  if (chunks.sample_data.size % chunks.format.block_align != 0) {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  return ryx::ok(chunks);
}

} // namespace engine::audio

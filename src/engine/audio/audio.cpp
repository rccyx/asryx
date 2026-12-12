#include "engine/audio/audio.hpp"

#include "engine/audio/file/file.hpp"
#include "engine/audio/pcm/pcm.hpp"
#include "engine/audio/wav/wav.hpp"

namespace engine::audio {

ryx::Result<std::vector<float>, std::error_code> read_pcm16_wav(const std::string& path)
{
  return read_audio_file(path).and_then(parse_pcm16_wav).and_then(decode_pcm16);
}

} // namespace engine::audio

#ifndef ASRYX_ENGINE_AUDIO_HPP
#define ASRYX_ENGINE_AUDIO_HPP

#include "engine/audio/file/file.hpp"
#include "engine/audio/pcm/pcm.hpp"
#include "engine/audio/wav/chunk/chunk.hpp"
#include "engine/audio/wav/riff/riff.hpp"
#include "platform/descriptor.hpp"

#include <ryx/ryx.hpp>
#include <string>
#include <vector>

namespace engine::audio {

ryx::Result<WavSampleData, std::error_code> pcm_data(const WavChunks& chunks);

inline auto parse_pcm16_wav(const std::vector<std::uint8_t>& bytes)
{
  return ryx::run<"RiffInvalid">([&bytes] { return validate_riff_wave(bytes); })
      .next<"ChunksInvalid">([&bytes](std::size_t end) { return read_wav_chunks(bytes, end); })
      .next<"SampleDataInvalid">(validate_sample_data)
      .next<"FormatInvalid">(pcm_data)
      .next<"PcmDecodeFailed">(decode_pcm16);
}

inline auto read_pcm16_wav(std::string path)
{
  return ryx::run<"WavOpenFailed">([path] {
           return open_wav(path).transform([](int fd) { return platform::Descriptor(fd); });
         })
      .next([](platform::Descriptor& file) {
        return ryx::run<"WavStatFailed">([&file] { return wav_size(file.get()); })
            .next<"WavSizeInvalid">(validate_wav_size)
            .next<"WavReadFailed">(
                [&file](std::size_t size) { return read_wav_bytes(file.get(), size); })
            .next<"WavCloseFailed">([&file](std::vector<std::uint8_t>& bytes) {
              return file.close_now().transform([&bytes] { return std::move(bytes); });
            });
      })
      .next(parse_pcm16_wav)
      .ctx(std::move(path));
}

} // namespace engine::audio

#endif // ASRYX_ENGINE_AUDIO_HPP

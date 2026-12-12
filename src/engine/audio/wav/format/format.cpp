#include "engine/audio/wav/format/format.hpp"

#include "engine/audio/wav/riff/riff.hpp"
#include "engine/audio/wav/wav.hpp"

#include <array>
#include <cstring>

namespace engine::audio {

namespace {

constexpr std::uint16_t WAV_PCM = 1;
constexpr std::uint16_t WAV_EXTENSIBLE = 65534;
constexpr std::uint16_t WAV_EXTENSIBLE_EXTRA_SIZE = 22;
constexpr size_t WAV_BASE_FORMAT_SIZE = 16;
constexpr size_t WAV_FORMAT_EX_SIZE = 18;
constexpr size_t WAV_EXTENSIBLE_FORMAT_SIZE = 40;

constexpr std::array<std::uint8_t, 16> PCM_SUBFORMAT_GUID = {
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

ryx::Result<std::uint16_t, std::error_code> _read_wav_extensible_format(const WavFormatRead& read)
{
  const auto& bytes = *read.bytes;

  if (read.chunk_size < WAV_EXTENSIBLE_FORMAT_SIZE) {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  const auto extra_size = read_u16_le(bytes, read.offset + 16);
  const auto valid_bits = read_u16_le(bytes, read.offset + 18);
  if (!extra_size)
    return ryx::err(extra_size.error());
  if (!valid_bits)
    return ryx::err(valid_bits.error());

  if (*extra_size < WAV_EXTENSIBLE_EXTRA_SIZE ||
      WAV_FORMAT_EX_SIZE + static_cast<size_t>(*extra_size) > read.chunk_size)
  {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  if (std::memcmp(bytes.data() + read.offset + 24, PCM_SUBFORMAT_GUID.data(),
                  PCM_SUBFORMAT_GUID.size()) != 0)
  {
    return ryx::err(std::make_error_code(std::errc::not_supported));
  }

  return ryx::ok(*valid_bits);
}

} // namespace

ryx::Result<WavFormat, std::error_code> read_wav_format(const WavFormatRead& read)
{
  const auto& bytes = *read.bytes;

  if (read.chunk_size < WAV_BASE_FORMAT_SIZE ||
      !has_range({.total_size = bytes.size(), .offset = read.offset, .length = read.chunk_size}))
  {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  const auto audio_format = read_u16_le(bytes, read.offset);
  const auto channels = read_u16_le(bytes, read.offset + 2);
  const auto sample_rate = read_u32_le(bytes, read.offset + 4);
  const auto byte_rate = read_u32_le(bytes, read.offset + 8);
  const auto block_align = read_u16_le(bytes, read.offset + 12);
  const auto bits_per_sample = read_u16_le(bytes, read.offset + 14);

  if (!audio_format)
    return ryx::err(audio_format.error());
  if (!channels)
    return ryx::err(channels.error());
  if (!sample_rate)
    return ryx::err(sample_rate.error());
  if (!byte_rate)
    return ryx::err(byte_rate.error());
  if (!block_align)
    return ryx::err(block_align.error());
  if (!bits_per_sample)
    return ryx::err(bits_per_sample.error());

  std::uint16_t valid_bits_per_sample = *bits_per_sample;
  if (*audio_format == WAV_EXTENSIBLE) {
    const auto valid_bits = _read_wav_extensible_format(read);
    if (!valid_bits) {
      return ryx::err(valid_bits.error());
    }

    valid_bits_per_sample = *valid_bits;
  }
  else if (*audio_format != WAV_PCM) {
    return ryx::err(std::make_error_code(std::errc::not_supported));
  }

  return ryx::ok(WavFormat{.audio_format = *audio_format,
                           .channels = *channels,
                           .sample_rate = *sample_rate,
                           .byte_rate = *byte_rate,
                           .block_align = *block_align,
                           .bits_per_sample = *bits_per_sample,
                           .valid_bits_per_sample = valid_bits_per_sample});
}

ryx::Result<void, std::error_code> validate_wav_format(const WavFormat& format)
{
  if (format.channels != WAV_CHANNELS || format.sample_rate != WAV_SAMPLE_RATE ||
      format.bits_per_sample != WAV_BITS_PER_SAMPLE ||
      format.valid_bits_per_sample != WAV_BITS_PER_SAMPLE)
  {
    return ryx::err(std::make_error_code(std::errc::not_supported));
  }

  if (format.block_align != WAV_BLOCK_ALIGN) {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  if (format.byte_rate != WAV_BYTE_RATE) {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  return ryx::ok();
}

} // namespace engine::audio

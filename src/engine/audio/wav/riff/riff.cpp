#include "engine/audio/wav/riff/riff.hpp"

#include <cstring>

namespace engine::audio {

bool has_range(const ByteRange& range)
{
  return range.offset <= range.total_size && range.length <= range.total_size - range.offset;
}

bool chunk_is(const std::vector<std::uint8_t>& bytes, const ChunkId& chunk)
{
  return has_range({.total_size = bytes.size(), .offset = chunk.offset, .length = 4}) &&
         std::memcmp(bytes.data() + chunk.offset, chunk.id, 4) == 0;
}

ryx::Result<std::uint16_t, std::error_code> read_u16_le(const std::vector<std::uint8_t>& bytes,
                                                        size_t offset)
{
  if (!has_range({.total_size = bytes.size(), .offset = offset, .length = 2})) {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  return ryx::ok(static_cast<std::uint16_t>(
      static_cast<std::uint16_t>(bytes[offset]) |
      static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset + 1]) << 8U)));
}

ryx::Result<std::uint32_t, std::error_code> read_u32_le(const std::vector<std::uint8_t>& bytes,
                                                        size_t offset)
{
  if (!has_range({.total_size = bytes.size(), .offset = offset, .length = 4})) {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  return ryx::ok(static_cast<std::uint32_t>(bytes[offset]) |
                 (static_cast<std::uint32_t>(bytes[offset + 1]) << 8U) |
                 (static_cast<std::uint32_t>(bytes[offset + 2]) << 16U) |
                 (static_cast<std::uint32_t>(bytes[offset + 3]) << 24U));
}

ryx::Result<size_t, std::error_code> validate_riff_wave(const std::vector<std::uint8_t>& bytes)
{
  if (bytes.size() < 12 || !chunk_is(bytes, {.offset = 0, .id = "RIFF"}) ||
      !chunk_is(bytes, {.offset = 8, .id = "WAVE"}))
  {
    return ryx::err(std::make_error_code(std::errc::not_supported));
  }

  const auto declared_size = read_u32_le(bytes, 4);
  if (!declared_size) {
    return ryx::err(declared_size.error());
  }

  const std::uint64_t declared_file_size = static_cast<std::uint64_t>(*declared_size) + 8U;
  if (declared_file_size != bytes.size()) {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  return ryx::ok(bytes.size());
}

} // namespace engine::audio

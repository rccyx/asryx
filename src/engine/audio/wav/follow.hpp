#ifndef ASRYX_ENGINE_AUDIO_WAV_FOLLOW_HPP
#define ASRYX_ENGINE_AUDIO_WAV_FOLLOW_HPP

#include <cstdint>
#include <filesystem>
#include <optional>
#include <ryx/result.hpp>
#include <system_error>
#include <vector>

namespace engine::audio {

class WavFollower final
{
public:
  static ryx::Result<WavFollower, std::error_code> open(const std::filesystem::path& path);

private:
  int _fd;
  std::int64_t _data_start;
  std::int64_t _offset;
  std::optional<std::int64_t> _data_end;
  std::vector<std::uint8_t> _bytes;

  ryx::Result<std::int64_t, std::error_code> _declared_end(std::int64_t size) const;
  ryx::Result<std::int64_t, std::error_code> _read_end(bool finalized);
  ryx::Result<std::vector<float>, std::error_code> _read_samples(std::int64_t end, bool finalized);

public:
  explicit WavFollower(int fd, std::int64_t offset);
  WavFollower(WavFollower&& other) noexcept;
  WavFollower(const WavFollower&) = delete;
  WavFollower& operator=(const WavFollower&) = delete;
  WavFollower& operator=(WavFollower&&) = delete;
  ~WavFollower();
  ryx::Result<std::vector<float>, std::error_code> read(bool finalized = false);
  // a range outside what was already read is a caller bug
  [[nodiscard]] ryx::Result<std::vector<float>, std::error_code>
  read_range(std::uint64_t begin, std::uint64_t end) const;
  [[nodiscard]] std::uint64_t samples_read() const;
  [[nodiscard]] bool complete() const;
  // fails with bad_message when the PCM already read runs past the header's data extent
  ryx::Result<void, std::error_code> recover_tail();
  [[nodiscard]] ryx::Result<void, std::error_code> sync() const;
};

} // namespace engine::audio
#endif

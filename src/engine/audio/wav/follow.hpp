#ifndef ASRYX_ENGINE_AUDIO_WAV_FOLLOW_HPP
#define ASRYX_ENGINE_AUDIO_WAV_FOLLOW_HPP

#include "error.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace engine::audio {

class WavFollower final
{
public:
  static yx::Result<WavFollower> open(const std::filesystem::path& path);

private:
  int _fd;
  std::int64_t _data_start;
  std::int64_t _offset;
  std::optional<std::int64_t> _data_end;
  std::vector<std::uint8_t> _bytes;

public:
  explicit WavFollower(int fd, std::int64_t offset);
  WavFollower(WavFollower&& other) noexcept;
  WavFollower(const WavFollower&) = delete;
  WavFollower& operator=(const WavFollower&) = delete;
  WavFollower& operator=(WavFollower&&) = delete;
  ~WavFollower();
  yx::Result<std::vector<float>> read(bool finalized = false);
  yx::Result<std::vector<float>> read_range(std::uint64_t begin, std::uint64_t end) const;
  [[nodiscard]] std::uint64_t samples_read() const;
  [[nodiscard]] bool complete() const;
  yx::Result<void> recover_tail();
  yx::Result<void> sync() const;
};

} // namespace engine::audio
#endif

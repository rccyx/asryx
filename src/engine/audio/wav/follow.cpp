#include "engine/audio/wav/follow.hpp"

#include "engine/audio/pcm/pcm.hpp"
#include "engine/audio/wav/format/format.hpp"
#include "engine/audio/wav/riff/riff.hpp"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace engine::audio {

namespace {

ryx::Result<std::int64_t, std::error_code> _data_offset(const std::vector<std::uint8_t>& head)
{
  if (head.size() < 44 || !chunk_is(head, {.offset = 0, .id = "RIFF"}) ||
      !chunk_is(head, {.offset = 8, .id = "WAVE"}))
  {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  bool format_ok = false;
  for (std::size_t pos = 12; pos + 8 <= head.size();) {
    const auto bytes = read_u32_le(head, pos + 4);
    if (chunk_is(head, {.offset = pos, .id = "fmt "})) {
      const auto format = read_wav_format({.bytes = &head, .offset = pos + 8, .chunk_size = bytes});
      format_ok = format && validate_wav_format(*format).has_value();
    }
    if (chunk_is(head, {.offset = pos, .id = "data"})) {
      return format_ok ? ryx::ok(static_cast<std::int64_t>(pos + 8))
                       : ryx::Result<std::int64_t, std::error_code>(
                             ryx::err(std::make_error_code(std::errc::illegal_byte_sequence)));
    }
    const auto next = pos + 8 + static_cast<std::size_t>(bytes) + (bytes & 1U);
    if (next <= pos || next > head.size()) {
      break;
    }
    pos = next;
  }
  return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
}

} // namespace

WavFollower::WavFollower(int fd, std::int64_t offset)
    : _fd(fd)
    , _data_start(offset)
    , _offset(offset)
{
  _bytes.reserve(65536);
}
WavFollower::WavFollower(WavFollower&& other) noexcept
    : _fd(std::exchange(other._fd, -1))
    , _data_start(other._data_start)
    , _offset(other._offset)
    , _data_end(other._data_end)
    , _bytes(std::move(other._bytes))
{
}
WavFollower::~WavFollower()
{
  if (_fd >= 0) {
    ::close(_fd);
  }
}

ryx::Result<WavFollower, std::error_code> WavFollower::open(const std::filesystem::path& path)
{
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    return ryx::err(std::error_code(errno, std::generic_category()));
  }
  std::vector<std::uint8_t> head(4096);
  ssize_t count = 0;
  do {
    count = ::pread(fd, head.data(), head.size(), 0);
  } while (count < 0 && errno == EINTR);
  if (count < 0) {
    const std::error_code cause(errno, std::generic_category());
    ::close(fd);
    return ryx::err(cause);
  }
  head.resize(static_cast<std::size_t>(count));
  return _data_offset(head)
      .transform([fd](std::int64_t offset) { return WavFollower(fd, offset); })
      .transform_error([fd](std::error_code cause) {
        ::close(fd);
        return cause;
      });
}

ryx::Result<std::vector<float>, std::error_code> WavFollower::read(bool finalized)
{
  struct stat stat{};
  if (::fstat(_fd, &stat) != 0) {
    return ryx::err(std::error_code(errno, std::generic_category()));
  }
  if (stat.st_size < _offset) {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }
  if (finalized && !_data_end) {
    // in this branch, the writer has closed. Its exact data extent is now authoritative,
    // whereas the live RIFF/data sizes may have been placeholders.
    std::vector<std::uint8_t> sizes(8);
    if (::pread(_fd, sizes.data(), 4, 4) != 4 ||
        ::pread(_fd, sizes.data() + 4, 4, _data_start - 4) != 4)
    {
      return ryx::err(std::make_error_code(std::errc::io_error));
    }
    const auto riff_size = read_u32_le(sizes, 0);
    const auto data_size = read_u32_le(sizes, 4);
    const auto end = _data_start + data_size;
    if (static_cast<std::int64_t>(riff_size) + 8 != stat.st_size || data_size % 2 != 0 ||
        end > stat.st_size || end < _offset)
    {
      return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
    }
    _data_end = end;
  }
  auto end = _data_end.value_or(stat.st_size);
  if (!finalized && !_data_end) {
    // A closed writer may already have published a valid RIFF extent while
    // the controller has not yet published stream.finish. Don't read metadata.
    std::vector<std::uint8_t> sizes(8);
    if (::pread(_fd, sizes.data(), 4, 4) == 4 &&
        ::pread(_fd, sizes.data() + 4, 4, _data_start - 4) == 4)
    {
      const auto riff_size = read_u32_le(sizes, 0);
      const auto data_size = read_u32_le(sizes, 4);
      const auto declared_end = _data_start + data_size;
      if (static_cast<std::int64_t>(riff_size) + 8 == stat.st_size && data_size % 2 == 0 &&
          declared_end <= stat.st_size)
      {
        if (declared_end < _offset) {
          return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
        }
        end = declared_end;
      }
    }
  }
  const auto available = static_cast<std::size_t>(end - _offset);
  const auto count = std::min<std::size_t>(65536, available) & ~std::size_t{1};
  if (count == 0) {
    return ryx::ok(std::vector<float>{});
  }
  _bytes.resize(count);
  ssize_t n = 0;
  do {
    n = ::pread(_fd, _bytes.data(), count, _offset);
  } while (n < 0 && errno == EINTR);
  if (n < 0) {
    return ryx::err(std::error_code(errno, std::generic_category()));
  }
  n -= n % 2;
  if (n == 0) {
    if (finalized) {
      return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
    }
    return ryx::ok(std::vector<float>{});
  }
  auto samples = decode_pcm16({.bytes = &_bytes, .offset = 0, .size = static_cast<std::size_t>(n)});
  if (!samples) {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }
  _offset += n;
  return ryx::ok(*std::move(samples));
}

ryx::Result<std::vector<float>, std::error_code> WavFollower::read_range(std::uint64_t begin,
                                                                         std::uint64_t end) const
{
  // only PCM this follower already read is known to be on disk and final
  if (begin >= end || end > samples_read()) {
    return ryx::err(std::make_error_code(std::errc::result_out_of_range));
  }
  if (end - begin > 480000) {
    return ryx::err(std::make_error_code(std::errc::value_too_large));
  }
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>((end - begin) * 2));
  std::size_t offset = 0;
  while (offset < bytes.size()) {
    const auto count = ::pread(_fd, bytes.data() + offset, bytes.size() - offset,
                               _data_start + static_cast<std::int64_t>((begin * 2) + offset));
    if (count < 0 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      return ryx::err(std::error_code{count < 0 ? errno : EIO, std::generic_category()});
    }
    offset += static_cast<std::size_t>(count);
  }
  return decode_pcm16({.bytes = &bytes, .offset = 0, .size = bytes.size()});
}

std::uint64_t WavFollower::samples_read() const
{
  return static_cast<std::uint64_t>(_offset - _data_start) / 2;
}

bool WavFollower::complete() const
{
  return _data_end && _offset == *_data_end;
}

ryx::Result<void, std::error_code> WavFollower::sync() const
{
  int status = 0;
  do {
    status = ::fdatasync(_fd);
  } while (status < 0 && errno == EINTR);
  if (status != 0) {
    return ryx::err(std::error_code{errno, std::generic_category()});
  }
  return ryx::ok();
}

ryx::Result<void, std::error_code> WavFollower::recover_tail()
{
  // only called after capture has stopped and strict finalization failed.
  struct stat stat{};
  if (::fstat(_fd, &stat) != 0) {
    return ryx::err(std::error_code{errno, std::generic_category()});
  }
  // the file shrank below what was already consumed
  if (stat.st_size < _offset) {
    return ryx::err(std::make_error_code(std::errc::bad_message));
  }

  std::vector<std::uint8_t> sizes(8);
  if (::pread(_fd, sizes.data(), 4, 4) == 4 &&
      ::pread(_fd, sizes.data() + 4, 4, _data_start - 4) == 4)
  {
    const auto riff_size = read_u32_le(sizes, 0);
    const auto data_size = read_u32_le(sizes, 4);
    const auto end = _data_start + data_size;
    if (static_cast<std::int64_t>(riff_size) + 8 == stat.st_size && data_size % 2 == 0 &&
        end <= stat.st_size)
    {
      // don't consume metadata from a correctly bounded data chunk
      if (_offset > end) {
        return ryx::err(std::make_error_code(std::errc::bad_message));
      }
      _data_end = end;
      return ryx::ok();
    }
  }

  //  the known recording format is mono PCM16. A crashed writer may leave
  // stale length fields or a single incomplete sample at the end.
  const auto remaining = stat.st_size - _offset;
  _data_end = stat.st_size - (remaining % 2);
  return ryx::ok();
}

} // namespace engine::audio

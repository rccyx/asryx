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

ryx::Result<std::int64_t, std::error_code> _payload(std::size_t offset, bool valid)
{
  if (!valid)
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  return ryx::ok(static_cast<std::int64_t>(offset));
}

ryx::Result<std::int64_t, std::error_code> _data_offset(const std::vector<std::uint8_t>& head)
{
  if (head.size() < 44 || !chunk_is(head, {.offset = 0, .id = "RIFF"}) ||
      !chunk_is(head, {.offset = 8, .id = "WAVE"}))
  {
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  }

  bool format_ok = false;
  for (std::size_t pos = 12; pos <= head.size() - 8;) {
    const auto bytes = read_u32_le(head, pos + 4);
    if (chunk_is(head, {.offset = pos, .id = "fmt "})) {
      const auto format = read_wav_format({.bytes = &head, .offset = pos + 8, .chunk_size = bytes});
      format_ok = format.and_then(validate_wav_format).has_value();
    }
    if (chunk_is(head, {.offset = pos, .id = "data"})) {
      return _payload(pos + 8, format_ok);
    }
    const auto padded = static_cast<std::uint64_t>(bytes) + (bytes & 1U);
    if (padded > head.size() - pos - 8) {
      break;
    }
    pos += 8 + static_cast<std::size_t>(padded);
  }
  return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
}

std::error_code _read_error(ssize_t count)
{
  return {count < 0 ? errno : EIO, std::generic_category()};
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

ryx::Result<std::int64_t, std::error_code> WavFollower::_declared_end(std::int64_t size) const
{
  std::vector<std::uint8_t> sizes(8);
  if (::pread(_fd, sizes.data(), 4, 4) != 4 ||
      ::pread(_fd, sizes.data() + 4, 4, _data_start - 4) != 4)
    return ryx::err(std::make_error_code(std::errc::io_error));

  const auto riff_size = read_u32_le(sizes, 0);
  const auto data_size = read_u32_le(sizes, 4);
  const auto end = _data_start + data_size;
  if (static_cast<std::int64_t>(riff_size) + 8 != size || data_size % 2 != 0 || end > size)
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  return ryx::ok(end);
}

ryx::Result<std::int64_t, std::error_code> WavFollower::_read_end(bool finalized)
{
  struct stat stat{};
  if (::fstat(_fd, &stat) != 0)
    return ryx::err(std::error_code(errno, std::generic_category()));
  if (stat.st_size < _offset)
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  if (_data_end)
    return ryx::ok(*_data_end);

  // Live writers can leave placeholder sizes until they close the file.
  auto declared = _declared_end(stat.st_size);
  if (!finalized && !declared)
    return ryx::ok(stat.st_size);
  if (declared && *declared < _offset)
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  if (finalized && declared)
    _data_end = *declared;
  return declared;
}

ryx::Result<std::vector<float>, std::error_code> WavFollower::read(bool finalized)
{
  return _read_end(finalized).and_then(
      [this, finalized](std::int64_t end) { return _read_samples(end, finalized); });
}

ryx::Result<std::vector<float>, std::error_code> WavFollower::_read_samples(std::int64_t end,
                                                                            bool finalized)
{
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
      return ryx::err(_read_error(count));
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

  // A crashed writer can leave stale lengths or half a PCM16 sample.
  const auto remaining = stat.st_size - _offset;
  const auto end = _declared_end(stat.st_size).value_or(stat.st_size - (remaining % 2));
  if (_offset > end)
    return ryx::err(std::make_error_code(std::errc::bad_message));
  _data_end = end;
  return ryx::ok();
}

} // namespace engine::audio

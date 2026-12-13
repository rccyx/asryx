#include "engine/audio/file/file.hpp"

#include "platform/result.hpp"

#include <fcntl.h>
#include <limits>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace engine::audio {

ryx::Result<int, std::error_code> open_wav(const std::string& path)
{
  return platform::sys(open(path.c_str(), O_RDONLY | O_CLOEXEC));
}

ryx::Result<off_t, std::error_code> wav_size(int fd)
{
  struct stat status{};
  return platform::sys(fstat(fd, &status)).transform([&status](int) { return status.st_size; });
}

ryx::Result<std::size_t, std::error_code> validate_wav_size(off_t size)
{
  if (!std::in_range<std::size_t>(size) || size > std::numeric_limits<ssize_t>::max())
    return ryx::err(std::make_error_code(std::errc::file_too_large));
  if (size == 0)
    return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
  return ryx::ok(static_cast<std::size_t>(size));
}

// sized once up front, so a long recording is never held in memory twice
ryx::Result<std::vector<std::uint8_t>, std::error_code> read_wav_bytes(int fd, std::size_t size)
{
  std::vector<std::uint8_t> bytes(size);
  std::size_t done = 0;
  while (done < size) {
    const ssize_t count = read(fd, bytes.data() + done, size - done);
    if (count == -1 && errno == EINTR) {
      continue;
    }
    if (count == -1) {
      return ryx::err(std::error_code(errno, std::system_category()));
    }
    // end of file before the size fstat reported means the file shrank under us
    if (count == 0) {
      return ryx::err(std::make_error_code(std::errc::io_error));
    }
    done += static_cast<std::size_t>(count);
  }
  return ryx::ok(std::move(bytes));
}

} // namespace engine::audio

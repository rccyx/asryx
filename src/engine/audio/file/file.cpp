#include "engine/audio/file/file.hpp"

#include "platform/result.hpp"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace engine::audio {

namespace {

// sized once up front, so a long recording is never held in memory twice
ryx::Result<std::vector<std::uint8_t>, std::error_code> _read_all(int fd, std::size_t size)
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

} // namespace

ryx::Result<std::vector<std::uint8_t>, std::error_code> read_audio_file(const std::string& path)
{
  return platform::sys(open(path.c_str(), O_RDONLY | O_CLOEXEC)).and_then([](int fd) {
    struct stat status{};
    auto bytes = platform::sys(fstat(fd, &status)).and_then([fd, &status](int) {
      return _read_all(fd, static_cast<std::size_t>(status.st_size));
    });
    close(fd);
    return bytes;
  });
}

} // namespace engine::audio

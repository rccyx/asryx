#ifndef ASRYX_PLATFORM_DESCRIPTOR_HPP
#define ASRYX_PLATFORM_DESCRIPTOR_HPP

#include "platform/result.hpp"

#include <unistd.h>
#include <utility>

namespace platform {

// owns one descriptor so every path out of a pipeline closes it
class Descriptor final
{
private:
  int _fd;

public:
  explicit Descriptor(int fd)
      : _fd(fd)
  {
  }
  Descriptor(const Descriptor&) = delete;
  Descriptor& operator=(const Descriptor&) = delete;
  Descriptor(Descriptor&& other) noexcept
      : _fd(std::exchange(other._fd, -1))
  {
  }
  Descriptor& operator=(Descriptor&&) = delete;
  ~Descriptor()
  {
    if (_fd >= 0) {
      close(_fd);
    }
  }

  [[nodiscard]] int get() const
  {
    return _fd;
  }

  ryx::Result<void, std::error_code> close_now()
  {
    return sys(close(std::exchange(_fd, -1))).transform([](int) {});
  }
};

} // namespace platform

#endif // ASRYX_PLATFORM_DESCRIPTOR_HPP

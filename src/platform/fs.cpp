#include "platform/fs.hpp"

#include "constants/constants.hpp"
#include "platform/process/exec.hpp"
#include "platform/result.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace platform {

namespace {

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
  Descriptor(Descriptor&&) = delete;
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

ryx::Result<std::string, std::error_code> _drain(int fd)
{
  std::string content;
  std::array<char, 4096> buffer{};
  while (true) {
    const ssize_t count = read(fd, buffer.data(), buffer.size());
    if (count == -1 && errno == EINTR) {
      continue;
    }
    if (count <= 0) {
      return sys(static_cast<int>(count)).transform([&content](int) { return std::move(content); });
    }
    content.append(buffer.data(), static_cast<std::size_t>(count));
  }
}

} // namespace

ryx::Result<std::filesystem::path, std::string> home()
{
  // a relative HOME would scatter state wherever asryx happened to be started
  const char* const value = std::getenv("HOME");
  if (!value || !std::filesystem::path(value).is_absolute()) {
    return ryx::err(std::string(value ? value : ""));
  }

  return ryx::ok(std::filesystem::path(value));
}

// app::run refuses to start without an absolute HOME, so it's always set by the time we get here
std::filesystem::path home_directory()
{
  return std::getenv("HOME");
}

std::filesystem::path get_home_relative_path(const std::string& rel_path)
{
  return home_directory() / rel_path;
}

std::filesystem::path get_runtime_directory()
{
  return home_directory() / constants::runtime::state_dir_rel / "sessions" / "active";
}

bool is_owned_path(const std::filesystem::path& path)
{
  const auto root = home();
  if (!root) {
    return false;
  }

  const std::filesystem::path canonical_path = std::filesystem::weakly_canonical(path);
  const std::vector<std::filesystem::path> allowed =
      constants::paths::owned_home_paths(std::filesystem::weakly_canonical(*root));

  return std::ranges::any_of(allowed, [&canonical_path](const std::filesystem::path& prefix) {
    const auto relative =
        canonical_path.lexically_relative(std::filesystem::weakly_canonical(prefix));
    return !relative.empty() && relative.string().find("..") == std::string::npos;
  });
}

ryx::Result<std::string, std::error_code> read_file(const std::filesystem::path& path)
{
  return sys(open(path.c_str(), O_RDONLY | O_CLOEXEC)).and_then([](int fd) {
    const Descriptor file(fd);
    return _drain(file.get());
  });
}

ryx::Result<void, std::error_code> write_file(const std::filesystem::path& path,
                                              const std::string& content)
{
  return sys(open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600))
      .and_then([&content](int fd) {
        Descriptor file(fd);
        return process_detail::write_all(file.get(), content).and_then([&file] {
          return file.close_now();
        });
      });
}

ryx::Result<void, std::error_code> replace_file(const std::filesystem::path& path,
                                                const std::string& content)
{
  auto staged = path;
  staged += ".tmp";
  return write_file(staged, content).and_then([&] {
    return checked([&](std::error_code& error) { std::filesystem::rename(staged, path, error); });
  });
}

ryx::Result<void, std::error_code> create_directories(const std::filesystem::path& path)
{
  return checked(
      [&path](std::error_code& error) { std::filesystem::create_directories(path, error); });
}

ryx::Result<void, std::error_code> safe_delete_file(const std::filesystem::path& path)
{
  if (!is_owned_path(path)) {
    return ryx::err(std::make_error_code(std::errc::permission_denied));
  }

  // remove reports a missing file as false, not as an error, so absence is already success
  return checked([&path](std::error_code& error) { std::filesystem::remove(path, error); });
}

ryx::Result<void, std::error_code> safe_delete_directory(const std::filesystem::path& path)
{
  if (!is_owned_path(path)) {
    return ryx::err(std::make_error_code(std::errc::permission_denied));
  }

  return checked([&path](std::error_code& error) { std::filesystem::remove_all(path, error); });
}

} // namespace platform

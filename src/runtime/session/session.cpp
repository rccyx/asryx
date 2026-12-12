#include "runtime/session/session.hpp"

#include "constants/constants.hpp"
#include "platform/fs.hpp"
#include "platform/process.hpp"
#include "platform/result.hpp"
#include "runtime/session/storage.hpp"
#include "runtime/stream/stream.hpp"

#include <cctype>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace runtime::session {

namespace {

class SessionLock final
{
private:
  int _fd = -1;

public:
  [[nodiscard]] bool held() const
  {
    return _fd >= 0;
  }

  void hold(int fd)
  {
    _fd = fd;
  }

  void release()
  {
    if (held()) {
      close(std::exchange(_fd, -1));
    }
  }
};

SessionLock& _session_lock()
{
  static SessionLock lock;
  return lock;
}

std::filesystem::path _lock_dir_path(const std::filesystem::path& runtime_dir)
{
  return runtime_dir.parent_path() / std::string(constants::runtime::lock_dir_name);
}

std::filesystem::path _state_path(const std::filesystem::path& runtime_dir)
{
  return runtime_dir / std::string(constants::runtime::state_file);
}

bool _has_live_lock(const std::filesystem::path& runtime_dir)
{
  const int fd = open(_lock_dir_path(runtime_dir).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) {
    return false;
  }
  const bool held = flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK;
  close(fd);
  return held;
}

std::string _read_text_file(const std::filesystem::path& path)
{
  if (!std::filesystem::exists(path)) {
    return "";
  }

  std::ifstream file(path);
  if (!file.is_open()) {
    return "";
  }

  std::string output;
  std::string line;

  while (std::getline(file, line)) {
    output += line;
    output += '\n';
  }

  return output;
}

std::string _read_state(const std::filesystem::path& runtime_dir)
{
  const auto state_file = _state_path(runtime_dir);
  if (!std::filesystem::exists(state_file)) {
    return "";
  }

  std::ifstream file(state_file);
  std::string state;
  if (file >> state) {
    return state;
  }

  return "";
}

} // namespace

std::filesystem::path cancel_marker_path(const std::filesystem::path& runtime_dir)
{
  return runtime_dir / std::string(constants::runtime::cancel_marker_file);
}

std::filesystem::path recorder_wav_path(const std::filesystem::path& runtime_dir)
{
  return runtime_dir / std::string(constants::runtime::recorder_wav_file);
}

std::filesystem::path recorder_error_path(const std::filesystem::path& runtime_dir)
{
  return runtime_dir / std::string(constants::runtime::recorder_error_file);
}

std::filesystem::path recorder_pid_path(const std::filesystem::path& runtime_dir)
{
  return runtime_dir / std::string(constants::runtime::recorder_pid_file);
}

ryx::Result<bool, std::error_code> acquire_lock(const std::filesystem::path& runtime_dir)
{
  // the state root is private to the user, so its parents may be shared but it isn't
  const auto root = runtime_dir.parent_path().parent_path();
  auto& lock = _session_lock();
  return platform::create_directories(root.parent_path())
      .and_then([&root]() -> ryx::Result<void, std::error_code> {
        if (::mkdir(root.c_str(), 0700) != 0 && errno != EEXIST) {
          return ryx::err(std::error_code(errno, std::system_category()));
        }
        return ryx::ok();
      })
      .and_then([&runtime_dir] { return platform::create_directories(runtime_dir.parent_path()); })
      .and_then([&]() -> ryx::Result<bool, std::error_code> {
        if (lock.held()) {
          return ryx::ok(false);
        }
        const auto path = _lock_dir_path(runtime_dir);
        return platform::sys(open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600))
            .and_then([&lock](int fd) -> ryx::Result<bool, std::error_code> {
              if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
                lock.hold(fd);
                return ryx::ok(true);
              }
              const int error = errno;
              close(fd);
              if (error == EWOULDBLOCK) {
                return ryx::ok(false);
              }
              return ryx::err(std::error_code(error, std::system_category()));
            });
      });
}

void release_lock()
{
  _session_lock().release();
}

std::optional<pid_t> live_recorder_pid(const std::filesystem::path& runtime_dir)
{
  std::ifstream file(recorder_pid_path(runtime_dir));
  return platform::read_live_process(file);
}

ryx::Result<void, std::error_code> write_recorder_pid(const std::filesystem::path& runtime_dir,
                                                      pid_t pid)
{
  return platform::process_identity(pid).and_then([&runtime_dir](const std::string& identity) {
    return platform::write_file(recorder_pid_path(runtime_dir), identity + "\n");
  });
}

ryx::Result<void, std::error_code> clean_payload(const std::filesystem::path& runtime_dir)
{
  return stream::cancel_worker(runtime_dir).and_then([&runtime_dir] {
    return platform::safe_delete_directory(runtime_dir);
  });
}

ryx::Result<void, std::error_code> write_state(const std::filesystem::path& runtime_dir,
                                               std::string_view state)
{
  return platform::create_directories(runtime_dir).and_then([&] {
    return platform::write_file(_state_path(runtime_dir), std::string(state) + "\n");
  });
}

std::string status_for(const std::filesystem::path& runtime_dir)
{
  if (!current_boot(runtime_dir)) {
    return std::string(constants::runtime::idle_state);
  }
  const auto state = _read_state(runtime_dir);

  if (state == constants::runtime::transcribing_state && _has_live_lock(runtime_dir)) {
    return std::string(constants::runtime::transcribing_state);
  }

  if (stream::active(runtime_dir) || live_recorder_pid(runtime_dir).has_value()) {
    return std::string(constants::runtime::recording_state);
  }

  return std::string(constants::runtime::idle_state);
}

bool wait_for_idle(const std::filesystem::path& runtime_dir)
{
  for (int attempt = 0; attempt < 100; ++attempt) {
    if (status_for(runtime_dir) == constants::runtime::idle_state) {
      return true;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }

  return status_for(runtime_dir) == constants::runtime::idle_state;
}

ryx::Result<bool, std::error_code> create_cancel_marker(const std::filesystem::path& runtime_dir)
{
  const auto marker_path = cancel_marker_path(runtime_dir);
  const int fd = open(marker_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd == -1 && (errno == EEXIST || errno == ENOENT)) {
    return ryx::ok(false);
  }
  // the marker's existence is the whole signal, so nothing written means nothing to flush
  return platform::sys(fd).transform([](int created) {
    close(created);
    return true;
  });
}

bool cancel_requested(const std::filesystem::path& runtime_dir)
{
  return std::filesystem::exists(cancel_marker_path(runtime_dir));
}

std::string trim(std::string value)
{
  while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())) != 0) {
    value.pop_back();
  }

  size_t start = 0;
  while (start < value.size() && std::isspace(static_cast<unsigned char>(value[start])) != 0) {
    ++start;
  }

  return value.substr(start);
}

std::string recorder_error_text(const std::filesystem::path& runtime_dir)
{
  return trim(_read_text_file(recorder_error_path(runtime_dir)));
}

ryx::Result<std::filesystem::path, std::error_code>
write_log(const std::filesystem::path& runtime_dir, const std::string& content)
{
  auto path = runtime_dir / std::string(constants::runtime::error_log_file);
  return platform::create_directories(runtime_dir)
      .and_then([&] { return platform::write_file(path, content); })
      .transform([&path] { return path; });
}

} // namespace runtime::session

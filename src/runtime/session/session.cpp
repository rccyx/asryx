#include "runtime/session/session.hpp"

#include "constants/constants.hpp"
#include "platform/fs.hpp"
#include "platform/process.hpp"
#include "runtime/session/storage.hpp"
#include "runtime/stream/stream.hpp"

#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <string>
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

yx::Result<void> _create_directory(const std::filesystem::path& path)
{
  std::error_code error;
  std::filesystem::create_directories(path, error);
  if (error) {
    return yx::fail(yx::ErrorCode::filesystem,
                    "failed to create runtime directory: " + error.message());
  }

  return yx::ok();
}

yx::Result<void> _write_text_file(const std::filesystem::path& path, const std::string& content)
{
  std::ofstream file(path);
  if (!file.is_open()) {
    return yx::fail(yx::ErrorCode::filesystem, "failed to open file for writing: " + path.string());
  }
  file << content;
  if (!file) {
    return yx::fail(yx::ErrorCode::filesystem, "failed to write file: " + path.string());
  }
  file.flush();
  if (!file) {
    return yx::fail(yx::ErrorCode::filesystem, "failed to flush file: " + path.string());
  }
  file.close();
  if (!file) {
    return yx::fail(yx::ErrorCode::filesystem, "failed to close file: " + path.string());
  }
  return yx::ok();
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

yx::Result<bool> acquire_lock(const std::filesystem::path& runtime_dir)
{
  if (runtime_dir.empty()) {
    return yx::fail(yx::ErrorCode::filesystem, "HOME environment variable not set");
  }
  const auto root = runtime_dir.parent_path().parent_path();
  YX_TRY(_create_directory(root.parent_path()));
  if (::mkdir(root.c_str(), 0700) != 0 && errno != EEXIST) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot create session state directory");
  }
  YX_TRY(_create_directory(runtime_dir.parent_path()));
  auto& lock = _session_lock();
  if (lock.held()) {
    return yx::ok(false);
  }
  const int fd =
      open(_lock_dir_path(runtime_dir).c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot open session lock");
  }
  if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
    const int error = errno;
    close(fd);
    if (error == EWOULDBLOCK) {
      return yx::ok(false);
    }
    return yx::fail(yx::ErrorCode::filesystem, "cannot acquire session lock");
  }
  lock.hold(fd);
  return yx::ok(true);
}

yx::Result<void> release_lock(const std::filesystem::path& runtime_dir)
{
  (void)runtime_dir;
  _session_lock().release();
  return yx::ok();
}

std::optional<pid_t> live_recorder_pid(const std::filesystem::path& runtime_dir)
{
  std::ifstream file(recorder_pid_path(runtime_dir));
  return platform::read_live_process(file);
}

yx::Result<void> write_recorder_pid(const std::filesystem::path& runtime_dir, pid_t pid)
{
  YX_TRY(identity, platform::process_identity(pid));
  return _write_text_file(recorder_pid_path(runtime_dir), identity + "\n");
}

yx::Result<void> clean_payload(const std::filesystem::path& runtime_dir)
{
  YX_TRY(stream::cancel_worker(runtime_dir));
  return platform::safe_delete_directory(runtime_dir);
}

yx::Result<void> write_state(const std::filesystem::path& runtime_dir, const std::string& state)
{
  const auto runtime_created = _create_directory(runtime_dir);
  if (!runtime_created) {
    return std::unexpected(runtime_created.error());
  }

  return _write_text_file(_state_path(runtime_dir), state + "\n");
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

yx::Result<bool> create_cancel_marker(const std::filesystem::path& runtime_dir)
{
  const auto marker_path = cancel_marker_path(runtime_dir);
  const int fd = open(marker_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd == -1) {
    if (errno == EEXIST || errno == ENOENT) {
      return yx::ok(false);
    }

    return yx::fail(yx::ErrorCode::filesystem,
                    "failed to create cancel marker: " + marker_path.string());
  }

  const int close_status = close(fd);
  if (close_status == -1) {
    const auto deleted = platform::safe_delete_file(marker_path);
    if (!deleted) {
      return std::unexpected(deleted.error());
    }

    return yx::fail(yx::ErrorCode::filesystem,
                    "failed to close cancel marker: " + std::string(std::strerror(errno)));
  }

  return yx::ok(true);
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

yx::Result<std::filesystem::path> write_log(const std::filesystem::path& runtime_dir,
                                            const std::string& content)
{
  const auto runtime_created = _create_directory(runtime_dir);
  if (!runtime_created) {
    return std::unexpected(runtime_created.error());
  }

  auto path = runtime_dir / std::string(constants::runtime::error_log_file);
  const auto written = _write_text_file(path, content);
  if (!written) {
    return std::unexpected(written.error());
  }

  return yx::ok(std::move(path));
}

} // namespace runtime::session

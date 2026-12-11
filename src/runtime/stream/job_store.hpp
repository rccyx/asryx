#ifndef ASRYX_STREAM_JOB_STORE_HPP
#define ASRYX_STREAM_JOB_STORE_HPP

#include "engine/transcription/rolling/jobs.hpp"

#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <unistd.h>

namespace runtime::stream::worker {

class TranscriptFile final
{
private:
  int _fd;

public:
  explicit TranscriptFile(const std::filesystem::path& path)
      : _fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600))
  {
  }
  TranscriptFile(const TranscriptFile&) = delete;
  TranscriptFile& operator=(const TranscriptFile&) = delete;
  TranscriptFile(TranscriptFile&&) = delete;
  TranscriptFile& operator=(TranscriptFile&&) = delete;
  ~TranscriptFile()
  {
    if (_fd >= 0) {
      ::close(_fd);
    }
  }
  [[nodiscard]] bool valid() const
  {
    return _fd >= 0;
  }

  [[nodiscard]] yx::Result<void> append(std::string_view text) const
  {
    while (!text.empty()) {
      const auto bytes = ::write(_fd, text.data(), text.size());
      if (bytes < 0 && errno == EINTR) {
        continue;
      }
      if (bytes <= 0) {
        return yx::fail(yx::ErrorCode::filesystem, "cannot save rolling transcript");
      }
      text.remove_prefix(static_cast<std::size_t>(bytes));
    }
    int status = 0;
    do {
      status = ::fdatasync(_fd);
    } while (status < 0 && errno == EINTR);
    if (status != 0) {
      return yx::fail(yx::ErrorCode::filesystem, "cannot sync rolling transcript");
    }
    return yx::ok();
  }
};

class JobStore final
{
public:
  explicit JobStore(std::filesystem::path dir);
  yx::Result<void> save(const engine::transcription::rolling::Job& job) const;
  yx::Result<engine::transcription::rolling::Job> load(std::uint64_t id) const;
  yx::Result<void> write_coverage(std::uint64_t count, std::uint64_t end) const;

private:
  std::filesystem::path _dir;
};

} // namespace runtime::stream::worker
#endif

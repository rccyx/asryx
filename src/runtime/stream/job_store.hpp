#ifndef ASRYX_STREAM_JOB_STORE_HPP
#define ASRYX_STREAM_JOB_STORE_HPP

#include "engine/transcription/rolling/jobs.hpp"

#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <ryx/result.hpp>
#include <string_view>
#include <system_error>
#include <unistd.h>

namespace runtime::stream::worker {

class TranscriptFile final
{
private:
  int _fd;
  int _opened;

public:
  // O_EXCL by default, since a transcript is written once. job temps pass O_TRUNC
  explicit TranscriptFile(const std::filesystem::path& path, int mode = O_EXCL)
      : _fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_NOFOLLOW | mode, 0600))
      , _opened(_fd >= 0 ? 0 : errno)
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
  // the errno open failed with, so callers report why the file couldn't be created
  [[nodiscard]] ryx::Result<void, std::error_code> opened() const
  {
    if (_fd < 0) {
      return ryx::err(std::error_code(_opened, std::generic_category()));
    }
    return ryx::ok();
  }

  [[nodiscard]] ryx::Result<void, std::error_code> append(std::string_view text) const
  {
    while (!text.empty()) {
      const auto bytes = ::write(_fd, text.data(), text.size());
      if (bytes < 0 && errno == EINTR) {
        continue;
      }
      if (bytes <= 0) {
        return ryx::err(std::error_code(bytes < 0 ? errno : EIO, std::generic_category()));
      }
      text.remove_prefix(static_cast<std::size_t>(bytes));
    }
    return _sync();
  }

private:
  ryx::Result<void, std::error_code> _sync() const
  {
    int status = 0;
    do {
      status = ::fdatasync(_fd);
    } while (status < 0 && errno == EINTR);
    if (status != 0) {
      return ryx::err(std::error_code(errno, std::generic_category()));
    }
    return ryx::ok();
  }
};

class JobStore final
{
public:
  explicit JobStore(std::filesystem::path dir);
  ryx::Result<void, std::error_code> save(const engine::transcription::rolling::Job& job) const;
  ryx::Result<void, std::error_code> transcript(std::string_view text) const;
  // a record that doesn't parse back into a sane job fails with bad_message
  ryx::Result<engine::transcription::rolling::Job, std::error_code> load(std::uint64_t id) const;
  ryx::Result<void, engine::transcription::rolling::Fault> write_coverage(std::uint64_t count,
                                                                          std::uint64_t end) const;

private:
  std::filesystem::path _dir;
};

} // namespace runtime::stream::worker
#endif

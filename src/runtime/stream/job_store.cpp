#include "runtime/stream/job_store.hpp"

#include <array>
#include <cerrno>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <unistd.h>
#include <utility>

namespace runtime::stream::worker {
namespace {
namespace rolling = engine::transcription::rolling;
using Path = std::filesystem::path;

std::string _serialize(const rolling::Job& job)
{
  std::ostringstream out;
  out << job.id << ' ' << job.begin << ' ' << job.end << ' ' << job.attempt << ' '
      << static_cast<int>(job.state) << '\n';
  const auto& speech = job.speech;
  out << std::setprecision(std::numeric_limits<double>::max_digits10) << speech.end << ' '
      << speech.seconds << ' ' << speech.uncertain << ' ' << speech.detector_failed << ' '
      << speech.weak << ' ' << speech.intervals.size() << '\n';
  for (const auto& interval : speech.intervals) {
    out << interval.begin << ' ' << interval.end << '\n';
  }
  out << job.words.size() << '\n';
  for (const auto& word : job.words) {
    out << word.begin << ' ' << word.end << ' ' << word.timed << ' '
        << static_cast<double>(word.confidence) << ' ' << std::quoted(word.text) << '\n';
  }
  return out.str();
}

yx::Result<std::string> _read(const Path& path)
{
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot read rolling job");
  }
  std::string text;
  std::array<char, 4096> buffer{};
  while (in.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || in.gcount() > 0) {
    text.append(buffer.data(), static_cast<std::size_t>(in.gcount()));
  }
  if (!in.eof() || in.bad()) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot read complete rolling job");
  }
  return yx::ok(std::move(text));
}

yx::Result<void> _write(const Path& path, std::string_view text)
{
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot create rolling job");
  }
  bool valid = true;
  while (!text.empty()) {
    const auto n = ::write(fd, text.data(), text.size());
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      valid = false;
      break;
    }
    text.remove_prefix(static_cast<std::size_t>(n));
  }
  int status = 0;
  do {
    status = ::fdatasync(fd);
  } while (status < 0 && errno == EINTR);
  const int closed = ::close(fd);
  if (!valid || status != 0 || closed != 0) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot persist rolling job");
  }
  return yx::ok();
}

yx::Result<void> _sync_dir(const Path& dir)
{
  const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot open job directory");
  }
  int status = 0;
  do {
    status = ::fsync(fd);
  } while (status < 0 && errno == EINTR);
  const int closed = ::close(fd);
  if (status != 0 || closed != 0) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot sync job directory");
  }
  return yx::ok();
}
} // namespace

JobStore::JobStore(Path dir)
    : _dir(std::move(dir))
{
}

yx::Result<void> JobStore::save(const rolling::Job& job) const
{
  const auto path = _dir / ("chunk-" + std::to_string(job.id) + ".txt");
  auto tmp = path;
  tmp += ".tmp";
  const auto data = _serialize(job);
  for (unsigned attempt = 0; attempt < 3; ++attempt) {
    if (!_write(tmp, data)) {
      continue;
    }
    auto verified = _read(tmp);
    if (!verified || *verified != data) {
      continue;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec || !_sync_dir(_dir)) {
      continue;
    }
    verified = _read(path);
    if (verified && *verified == data) {
      return yx::ok();
    }
  }
  return yx::fail(yx::ErrorCode::filesystem, "cannot write and verify rolling job");
}

yx::Result<rolling::Job> JobStore::load(std::uint64_t id) const
{
  YX_TRY(text, _read(_dir / ("chunk-" + std::to_string(id) + ".txt")));
  std::istringstream in(text);
  rolling::Job job{};
  int state = 0;
  std::size_t count = 0;
  auto& speech = job.speech;
  if (!(in >> job.id >> job.begin >> job.end >> job.attempt >> state) || job.id != id ||
      job.begin >= job.end || job.end - job.begin > rolling::LIMIT || job.attempt > 8 ||
      state < 0 || state > 2 ||
      !(in >> speech.end >> speech.seconds >> speech.uncertain >> speech.detector_failed >>
        speech.weak >> count) ||
      count > rolling::LIMIT || speech.end > job.end - job.begin)
  {
    return yx::fail(yx::ErrorCode::filesystem, "invalid rolling job record");
  }
  job.state = static_cast<rolling::CoverageState>(state);
  for (std::size_t i = 0; i < count; ++i) {
    engine::transcription::vad::Interval interval{};
    if (!(in >> interval.begin >> interval.end) || interval.begin >= interval.end ||
        interval.end > job.end - job.begin)
    {
      return yx::fail(yx::ErrorCode::filesystem, "invalid rolling job speech interval");
    }
    speech.intervals.push_back(interval);
  }
  if (!(in >> count) || count > 10000) {
    return yx::fail(yx::ErrorCode::filesystem, "invalid rolling job word count");
  }
  for (std::size_t i = 0; i < count; ++i) {
    rolling::Word word{};
    if (!(in >> word.begin >> word.end >> word.timed >> word.confidence >>
          std::quoted(word.text)) ||
        word.begin < job.begin || word.end > job.end || word.begin > word.end)
    {
      return yx::fail(yx::ErrorCode::filesystem, "invalid rolling job word");
    }
    job.words.push_back(std::move(word));
  }
  in >> std::ws;
  if (!in.eof()) {
    return yx::fail(yx::ErrorCode::filesystem, "trailing rolling job data");
  }
  return yx::ok(std::move(job));
}

yx::Result<void> JobStore::write_coverage(std::uint64_t count, std::uint64_t end) const
{
  TranscriptFile ledger(_dir / "coverage.tsv");
  TranscriptFile unresolved(_dir / "unresolved.tsv");
  if (!ledger.valid() || !unresolved.valid()) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot create rolling coverage files");
  }
  std::uint64_t cursor = 0;
  for (std::uint64_t id = 0; id < count; ++id) {
    YX_TRY(job, load(id));
    const auto state = job.state == rolling::CoverageState::recognized   ? "recognized"
                       : job.state == rolling::CoverageState::unresolved ? "unresolved"
                                                                         : "likely_silence";
    YX_TRY(ledger.append(std::to_string(cursor) + "\t" + std::to_string(job.end) + "\t" + state +
                         "\n"));
    if (job.state == rolling::CoverageState::unresolved) {
      YX_TRY(unresolved.append(std::to_string(job.begin) + "\t" + std::to_string(job.end) + "\n"));
    }
    cursor = job.end;
  }
  if (cursor != end) {
    return yx::fail(yx::ErrorCode::transcription, "rolling coverage mismatch");
  }
  return yx::ok();
}

} // namespace runtime::stream::worker

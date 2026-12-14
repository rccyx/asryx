#include "runtime/stream/job_store.hpp"

#include "platform/report.hpp"
#include "platform/result.hpp"

#include <array>
#include <cerrno>
#include <fcntl.h>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <ryx/ryx.hpp>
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
      << speech.intervals.size() << '\n';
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

std::error_code _last_error()
{
  return {errno, std::generic_category()};
}

ryx::Result<std::string, std::error_code> _read(const Path& path)
{
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    return ryx::err(_last_error());
  }
  std::string text;
  std::array<char, 4096> buffer{};
  while (in.read(buffer.data(), static_cast<std::streamsize>(buffer.size())) || in.gcount() > 0) {
    text.append(buffer.data(), static_cast<std::size_t>(in.gcount()));
  }
  if (!in.eof() || in.bad()) {
    return ryx::err(std::make_error_code(std::errc::io_error));
  }
  return ryx::ok(std::move(text));
}

// fdatasync before returning, since a job only counts once it survives a crash
ryx::Result<void, std::error_code> _write(const Path& path, std::string_view text)
{
  const TranscriptFile file(path, O_TRUNC);
  return file.opened().and_then([&] { return file.append(text); });
}

ryx::Result<void, std::error_code> _sync_dir(const Path& dir)
{
  return platform::sys(::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0))
      .and_then([](int fd) {
        int status = 0;
        do {
          status = ::fsync(fd);
        } while (status < 0 && errno == EINTR);
        auto synced = platform::sys(status);
        ::close(fd);
        return synced;
      })
      .transform([](int) {});
}

// reading back what was written catches storage that acks writes it then loses
ryx::Result<void, std::error_code> _verify(const Path& path, std::string_view expected)
{
  return _read(path).and_then([&](const std::string& actual) -> ryx::Result<void, std::error_code> {
    if (actual != expected) {
      return ryx::err(std::make_error_code(std::errc::io_error));
    }
    return ryx::ok();
  });
}

ryx::Result<void, std::error_code> _publish(const Path& tmp, const Path& path)
{
  return platform::checked(
      [&](std::error_code& error) { std::filesystem::rename(tmp, path, error); });
}

ryx::Result<void, std::error_code> _checkpoint(const Path& path, std::string_view data)
{
  auto tmp = path;
  tmp += ".tmp";
  using Saved = ryx::Result<void, std::error_code>;
  for (unsigned attempt = 1;; ++attempt) {
    const auto failed = [attempt](const auto& failure) -> Saved {
      std::clog << platform::render(failure) << " attempt=" << attempt << '\n' << std::flush;
      return ryx::err(failure.cause);
    };
    auto saved =
        ryx::run<"CheckpointWriteFailed">([&] { return _write(tmp, data); })
            .next<"StagedVerificationFailed">([&] { return _verify(tmp, data); })
            .next<"CheckpointRenameFailed">([&] { return _publish(tmp, path); })
            .next<"DirectorySyncFailed">([&] { return _sync_dir(path.parent_path()); })
            .next<"CheckpointVerificationFailed">([&] { return _verify(path, data); })
            .ctx(path)
            .match([]() -> Saved { return ryx::ok(); }, ryx::on<"CheckpointWriteFailed">(failed),
                   ryx::on<"StagedVerificationFailed">(failed),
                   ryx::on<"CheckpointRenameFailed">(failed),
                   ryx::on<"DirectorySyncFailed">(failed),
                   ryx::on<"CheckpointVerificationFailed">(failed));
    if (saved || attempt == 3) {
      return saved;
    }
  }
}

ryx::Result<rolling::Job, std::error_code> _malformed()
{
  return ryx::err(std::make_error_code(std::errc::bad_message));
}

bool _read_intervals(std::istream& in, rolling::Job& job, std::size_t count)
{
  for (std::size_t i = 0; i < count; ++i) {
    engine::transcription::vad::Interval interval{};
    if (!(in >> interval.begin >> interval.end) || interval.begin >= interval.end ||
        interval.end > job.end - job.begin)
    {
      return false;
    }
    job.speech.intervals.push_back(interval);
  }
  return true;
}

bool _read_words(std::istream& in, rolling::Job& job)
{
  std::size_t count = 0;
  if (!(in >> count) || count > 10000) {
    return false;
  }
  for (std::size_t i = 0; i < count; ++i) {
    rolling::Word word{};
    if (!(in >> word.begin >> word.end >> word.timed >> word.confidence >>
          std::quoted(word.text)) ||
        word.begin < job.begin || word.end > job.end || word.begin > word.end)
    {
      return false;
    }
    job.words.push_back(std::move(word));
  }
  return true;
}

ryx::Result<rolling::Job, std::error_code> _parse_job(const std::string& text, std::uint64_t id)
{
  std::istringstream in(text);
  rolling::Job job{};
  int state = 0;
  std::size_t count = 0;
  auto& speech = job.speech;
  if (!(in >> job.id >> job.begin >> job.end >> job.attempt >> state) || job.id != id ||
      job.begin >= job.end || job.end - job.begin > rolling::LIMIT || job.attempt > 8 ||
      state < 0 || state > 2 ||
      !(in >> speech.end >> speech.seconds >> speech.uncertain >> speech.detector_failed >>
        count) ||
      count > rolling::LIMIT || speech.end > job.end - job.begin)
  {
    return _malformed();
  }
  job.state = static_cast<rolling::CoverageState>(state);
  if (!_read_intervals(in, job, count) || !_read_words(in, job))
    return _malformed();
  in >> std::ws;
  if (!in.eof()) {
    return _malformed();
  }
  return ryx::ok(std::move(job));
}

const char* _state_name(rolling::CoverageState state)
{
  switch (state) {
    case rolling::CoverageState::recognized:
      return "recognized";
    case rolling::CoverageState::unresolved:
      return "unresolved";
    default:
      return "likely_silence";
  }
}

} // namespace

JobStore::JobStore(Path dir)
    : _dir(std::move(dir))
{
}

ryx::Result<void, std::error_code> JobStore::save(const rolling::Job& job) const
{
  const auto path = _dir / ("chunk-" + std::to_string(job.id) + ".txt");
  return _checkpoint(path, _serialize(job));
}

ryx::Result<void, std::error_code> JobStore::transcript(std::string_view text) const
{
  return _checkpoint(_dir / "transcript.txt", text);
}

ryx::Result<rolling::Job, std::error_code> JobStore::load(std::uint64_t id) const
{
  return _read(_dir / ("chunk-" + std::to_string(id) + ".txt"))
      .and_then([id](const std::string& text) { return _parse_job(text, id); });
}

ryx::Result<void, rolling::Fault> JobStore::write_coverage(std::uint64_t count,
                                                           std::uint64_t end) const
{
  // a fault outside any one job carries the whole recording's extent
  const auto whole = [end](std::error_code cause) {
    return rolling::Fault{.job = 0, .begin = 0, .end = end, .cause = cause};
  };
  std::ostringstream rows;
  std::uint64_t cursor = 0;
  for (std::uint64_t id = 0; id < count; ++id) {
    const auto job = load(id);
    if (!job) {
      return ryx::err(rolling::Fault{.job = id,
                                     .begin = cursor,
                                     .end = end,
                                     .cause = job.error(),
                                     .operation = "read chunk for coverage"});
    }
    if (job->begin > cursor || job->end <= cursor || job->end > end) {
      return ryx::err(rolling::Fault{.job = id,
                                     .begin = job->begin,
                                     .end = job->end,
                                     .cause = std::make_error_code(std::errc::bad_message),
                                     .operation = "discontinuous coverage"});
    }
    rows << cursor << '\t' << job->end << '\t' << _state_name(job->state) << '\n';
    cursor = job->end;
  }
  if (cursor != end) {
    return ryx::err(whole(std::make_error_code(std::errc::bad_message)));
  }
  return _checkpoint(_dir / "coverage.tsv", rows.str()).transform_error(whole);
}

} // namespace runtime::stream::worker

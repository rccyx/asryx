#include "runtime/stream/job_store.hpp"

#include "platform/result.hpp"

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

ryx::Result<rolling::Job, std::error_code> _malformed()
{
  return ryx::err(std::make_error_code(std::errc::bad_message));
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
  auto tmp = path;
  tmp += ".tmp";
  const auto data = _serialize(job);
  const auto save = [&] {
    return _write(tmp, data)
        .and_then([&] { return _verify(tmp, data); })
        .and_then([&] { return _publish(tmp, path); })
        .and_then([&] { return _sync_dir(_dir); })
        .and_then([&] { return _verify(path, data); });
  };
  // a transient write or verify failure is worth two more tries before the job is lost
  auto result = save();
  for (unsigned attempt = 1; !result && attempt < 3; ++attempt) {
    result = save();
  }
  return result;
}

ryx::Result<rolling::Job, std::error_code> JobStore::load(std::uint64_t id) const
{
  return _read(_dir / ("chunk-" + std::to_string(id) + ".txt"))
      .and_then([id](const std::string& text) -> ryx::Result<rolling::Job, std::error_code> {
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
          return _malformed();
        }
        job.state = static_cast<rolling::CoverageState>(state);
        for (std::size_t i = 0; i < count; ++i) {
          engine::transcription::vad::Interval interval{};
          if (!(in >> interval.begin >> interval.end) || interval.begin >= interval.end ||
              interval.end > job.end - job.begin)
          {
            return _malformed();
          }
          speech.intervals.push_back(interval);
        }
        if (!(in >> count) || count > 10000) {
          return _malformed();
        }
        for (std::size_t i = 0; i < count; ++i) {
          rolling::Word word{};
          if (!(in >> word.begin >> word.end >> word.timed >> word.confidence >>
                std::quoted(word.text)) ||
              word.begin < job.begin || word.end > job.end || word.begin > word.end)
          {
            return _malformed();
          }
          job.words.push_back(std::move(word));
        }
        in >> std::ws;
        if (!in.eof()) {
          return _malformed();
        }
        return ryx::ok(std::move(job));
      });
}

ryx::Result<void, rolling::Fault> JobStore::write_coverage(std::uint64_t count,
                                                           std::uint64_t end) const
{
  // a fault outside any one job carries the whole recording's extent
  const auto whole = [end](std::error_code cause) {
    return rolling::Fault{.job = 0, .begin = 0, .end = end, .cause = cause};
  };
  TranscriptFile ledger(_dir / "coverage.tsv");
  TranscriptFile unresolved(_dir / "unresolved.tsv");
  if (auto opened = ledger.opened().and_then([&] { return unresolved.opened(); }); !opened) {
    return ryx::err(whole(opened.error()));
  }
  std::uint64_t cursor = 0;
  for (std::uint64_t id = 0; id < count; ++id) {
    auto written = load(id)
                       .transform_error([id](std::error_code cause) {
                         return rolling::Fault{.job = id, .begin = 0, .end = 0, .cause = cause};
                       })
                       .and_then([&](const rolling::Job& job) {
                         const auto at = [&job](std::error_code cause) {
                           return rolling::Fault{.job = job.id,
                                                 .begin = job.begin,
                                                 .end = job.end,
                                                 .cause = cause};
                         };
                         auto row =
                             ledger.append(std::to_string(cursor) + "\t" + std::to_string(job.end) +
                                           "\t" + _state_name(job.state) + "\n");
                         if (row && job.state == rolling::CoverageState::unresolved) {
                           row = unresolved.append(std::to_string(job.begin) + "\t" +
                                                   std::to_string(job.end) + "\n");
                         }
                         cursor = job.end;
                         return row.transform_error(at);
                       });
    if (!written) {
      return ryx::err(written.error());
    }
  }
  if (cursor != end) {
    return ryx::err(whole(std::make_error_code(std::errc::bad_message)));
  }
  return ryx::ok();
}

} // namespace runtime::stream::worker

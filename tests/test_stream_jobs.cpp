#include "engine/transcription/rolling/jobs.hpp"
#include "platform/fs.hpp"
#include "runtime/stream/job_store.hpp"
#include "tests/rolling_fakes.hpp"
#include "tests/tests.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <libassert/assert.hpp>
#include <map>
#include <system_error>
#include <unistd.h>

namespace {
namespace r = engine::transcription::rolling;
using Words = std::vector<r::Word>;
constexpr auto RATE = r::RATE;

struct Fixture
{
  std::vector<float> pcm;
  std::map<std::uint64_t, r::Job> records;
  std::vector<std::pair<unsigned, r::DecodePurpose>> calls;
  unsigned prepares = 0;
  bool silence = false;
  bool fail_forever = false;
  bool fail_recovery_read = false;
  unsigned recover_at = 3;
  std::map<unsigned, unsigned> attempts;
};

r::Jobs _jobs(Fixture& f)
{
  return r::Jobs(
      [&f](std::span<const float> audio, std::span<const std::int32_t>, const r::Speech&,
           r::DecodePurpose purpose) {
        const auto first = static_cast<unsigned>(audio.front());
        f.calls.emplace_back(first, purpose);
        if (first == 26 && (++f.attempts[first] < f.recover_at || f.fail_forever)) {
          return ryx::ok(rolling_fakes::heard(Words{
              {0, audio.size(), ","}
          }));
        }
        Words words;
        for (std::uint64_t begin = 0; begin < audio.size();) {
          const auto sample = audio[begin];
          auto end = begin + 1;
          while (end < audio.size() && audio[end] == sample) {
            ++end;
          }
          words.push_back({begin, end, " w" + std::to_string(static_cast<unsigned>(sample))});
          begin = end;
        }
        return ryx::ok(rolling_fakes::heard(std::move(words)));
      },
      [&f](std::span<const float> audio) {
        if (f.silence) {
          return r::Speech{.end = 0, .seconds = 0.0};
        }
        return r::Speech{.end = audio.size(),
                         .seconds = static_cast<double>(audio.size()) / RATE,
                         .intervals = {{0, audio.size()}}};
      },
      [&f] {
        ++f.prepares;
        return ryx::ok(std::vector<std::int32_t>{42});
      },
      [&f](std::uint64_t begin,
           std::uint64_t end) -> ryx::Result<std::vector<float>, std::error_code> {
        if (f.fail_recovery_read) {
          return ryx::err(std::make_error_code(std::errc::io_error));
        }
        return ryx::ok(std::vector<float>(f.pcm.begin() + static_cast<std::ptrdiff_t>(begin),
                                          f.pcm.begin() + static_cast<std::ptrdiff_t>(end)));
      },
      [&f](const r::Job& job) {
        f.records[job.id] = job;
        return ryx::ok();
      },
      [&f](std::uint64_t id) { return ryx::ok(f.records.at(id)); });
}

// each second of PCM holds its own index, so a decoded word says which second it came from
void _fill(Fixture& f, unsigned seconds)
{
  f.pcm.resize(seconds * RATE);
  for (std::uint64_t i = 0; i < f.pcm.size(); ++i) {
    const std::uint64_t second = (i / RATE) + 1;
    f.pcm[i] = static_cast<float>(second);
  }
}

void _out_of_order()
{
  Fixture f;
  _fill(f, 100);
  auto jobs = _jobs(f);
  for (std::uint64_t at = 0; at < f.pcm.size(); at += 5 * RATE) {
    const auto previous = jobs.count();
    ASSERT(jobs.append(std::span<const float>(f.pcm).subspan(at, 5 * RATE)));
    if (jobs.count() != previous && jobs.count() > 2 && jobs.pending()) {
      ASSERT(jobs.recover_one());
    }
  }
  ASSERT(f.records.at(1).state == r::CoverageState::unresolved);
  ASSERT(f.records.at(2).state == r::CoverageState::recognized);
  ASSERT(jobs.seal_tail());
  while (jobs.pending()) {
    ASSERT(jobs.recover_one());
  }
  ASSERT(f.records.at(1).state == r::CoverageState::recognized);
  std::string result;
  const auto complete = jobs.assemble([&](std::string_view text) {
    result += text;
    return ryx::ok();
  });
  ASSERT(complete && *complete);
  std::string expected;
  for (unsigned i = 1; i <= 100; ++i) {
    expected += " w" + std::to_string(i);
  }
  ASSERT(result == expected);
  ASSERT(f.prepares == 1);
}

void _recovery_keeps_job_after_read_failure()
{
  Fixture f;
  _fill(f, 80);
  auto jobs = _jobs(f);
  ASSERT(jobs.append(f.pcm));
  ASSERT(jobs.seal_tail());
  // audio after the seal has no job to land in, and assembling with work pending is refused
  const auto late = jobs.append(f.pcm);
  ASSERT(!late);
  ASSERT(late.error().cause == std::errc::invalid_argument);
  const auto early = jobs.assemble(
      [](std::string_view) -> ryx::Result<void, std::error_code> { return ryx::ok(); });
  ASSERT(!early);
  ASSERT(early.error().cause == std::errc::operation_in_progress);
  f.fail_recovery_read = true;
  // the fault names the job and the samples it covers, with the read's own cause
  const auto failed = jobs.recover_one();
  ASSERT(!failed);
  ASSERT(failed.error().job == 1);
  ASSERT(failed.error().begin == f.records.at(1).begin);
  ASSERT(failed.error().end == f.records.at(1).end);
  ASSERT(failed.error().cause == std::errc::io_error);
  ASSERT(jobs.pending());
  // the read callback sees this through its reference capture, which cppcheck can't follow
  // cppcheck-suppress redundantAssignment
  f.fail_recovery_read = false;
  while (jobs.pending()) {
    ASSERT(jobs.recover_one());
  }
  ASSERT(f.records.at(1).state == r::CoverageState::recognized);
}

void _exhausted_job_preserves_other_chunks()
{
  Fixture f;
  _fill(f, 80);
  f.fail_forever = true;
  auto jobs = _jobs(f);
  ASSERT(jobs.append(f.pcm));
  ASSERT(jobs.seal_tail());
  unsigned turns = 0;
  while (jobs.pending()) {
    ASSERT(++turns <= 7);
    ASSERT(jobs.recover_one());
  }
  ASSERT(f.records.at(1).attempt == 8);
  ASSERT(f.records.at(1).state == r::CoverageState::unresolved);
  ASSERT(f.records.at(2).state == r::CoverageState::recognized);
  std::string result;
  const auto complete = jobs.assemble([&](std::string_view text) {
    result += text;
    return ryx::ok();
  });
  ASSERT(complete && !*complete);
  ASSERT(result.find(" w1 ") != std::string::npos);
  ASSERT(result.ends_with(" w80"));
  ASSERT(result.find(',') == std::string::npos);
  ASSERT(!f.records.at(1).words.empty());
}

void _silence()
{
  for (const auto seconds : {0U, 1U, 45U}) {
    Fixture f;
    _fill(f, seconds);
    f.silence = true;
    auto jobs = _jobs(f);
    ASSERT(jobs.append(f.pcm));
    ASSERT(jobs.seal_tail());
    ASSERT(!jobs.pending());
    std::string result;
    const auto complete = jobs.assemble([&](std::string_view text) {
      result += text;
      return ryx::ok();
    });
    ASSERT(complete && *complete);
    ASSERT(result.empty());
    ASSERT(f.prepares == 0);
    ASSERT(f.calls.empty());
  }
}

void _store()
{
  const auto dir =
      platform::get_runtime_directory().parent_path() / ("jobs-test-" + std::to_string(::getpid()));
  std::filesystem::create_directories(dir);
  runtime::stream::worker::JobStore store(dir);
  r::Job job{
      .id = 0,
      .begin = 0,
      .end = RATE,
      .attempt = 1,
      .state = r::CoverageState::recognized,
      .words = {{0, RATE, " a \"quoted\" word\n", {}, true, 0.9F}},
      .speech = {.end = RATE, .seconds = 1.0, .intervals = {{0, RATE}}}
  };
  ASSERT(store.save(job));
  const auto loaded = store.load(0);
  ASSERT(loaded);
  ASSERT(loaded->words.front().text == job.words.front().text);
  ASSERT(loaded->words.front().confidence == job.words.front().confidence);
  ASSERT(loaded->speech.intervals.size() == 1);
  job.attempt = 2;
  ASSERT(store.save(job));
  ASSERT(store.load(0)->attempt == 2);
  ASSERT(store.write_coverage(1, RATE));

  // coverage that doesn't reach the recording's end is a broken ledger
  ASSERT(platform::safe_delete_file(dir / "coverage.tsv").has_value());
  ASSERT(platform::safe_delete_file(dir / "unresolved.tsv").has_value());
  const auto short_coverage = store.write_coverage(1, 2 * RATE);
  ASSERT(!short_coverage);
  ASSERT(short_coverage.error().cause == std::errc::bad_message);

  // a record that doesn't parse back is refused, and a missing one keeps its errno
  {
    std::ofstream corrupt(dir / "chunk-0.txt");
    corrupt << "not a job";
  }
  ASSERT(store.load(0).error() == std::errc::bad_message);
  ASSERT(store.load(7).error() == std::errc::no_such_file_or_directory);
  ASSERT(platform::safe_delete_directory(dir).has_value());
}
} // namespace

void run_test_stream_jobs()
{
  _out_of_order();
  _recovery_keeps_job_after_read_failure();
  _exhausted_job_preserves_other_chunks();
  _silence();
  _store();
  std::cout << "test_stream_jobs passed\n";
}

#include "engine/transcription/rolling/jobs.hpp"
#include "runtime/stream/job_store.hpp"
#include "tests/tests.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <libassert/assert.hpp>
#include <map>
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
  unsigned recover_at = 3;
  std::map<unsigned, unsigned> attempts;

  r::Jobs jobs()
  {
    return r::Jobs(
        [&](std::span<const float> audio, std::span<const std::int32_t>, r::Speech,
            r::DecodePurpose purpose) {
          const auto first = static_cast<unsigned>(audio.front());
          calls.emplace_back(first, purpose);
          if (first == 26 && (++attempts[first] < recover_at || fail_forever)) {
            return yx::ok(Words{
                {0, audio.size(), ","}
            });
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
          return yx::ok(std::move(words));
        },
        [&](std::span<const float> audio) {
          if (silence) {
            return yx::ok(r::Speech{.end = 0, .seconds = 0.0});
          }
          return yx::ok(r::Speech{.end = audio.size(),
                                  .seconds = static_cast<double>(audio.size()) / RATE,
                                  .intervals = {{0, audio.size()}}});
        },
        [&] {
          ++prepares;
          return yx::ok(std::vector<std::int32_t>{42});
        },
        [&](std::uint64_t begin, std::uint64_t end) {
          return yx::ok(std::vector<float>(pcm.begin() + static_cast<std::ptrdiff_t>(begin),
                                           pcm.begin() + static_cast<std::ptrdiff_t>(end)));
        },
        [&](const r::Job& job) {
          records[job.id] = job;
          return yx::ok();
        },
        [&](std::uint64_t id) { return yx::ok(records.at(id)); });
  }

  void fill(unsigned seconds)
  {
    pcm.resize(seconds * RATE);
    for (std::uint64_t i = 0; i < pcm.size(); ++i) {
      pcm[i] = static_cast<float>(i / RATE + 1);
    }
  }
};

void _out_of_order()
{
  Fixture f;
  f.fill(100);
  auto jobs = f.jobs();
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
    return yx::ok();
  });
  ASSERT(complete && *complete);
  std::string expected;
  for (unsigned i = 1; i <= 100; ++i) {
    expected += " w" + std::to_string(i);
  }
  ASSERT(result == expected);
  ASSERT(f.prepares == 1);
}

void _exhausted_job_preserves_other_chunks()
{
  Fixture f;
  f.fill(80);
  f.fail_forever = true;
  auto jobs = f.jobs();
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
    return yx::ok();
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
    f.fill(seconds);
    f.silence = true;
    auto jobs = f.jobs();
    ASSERT(jobs.append(f.pcm));
    ASSERT(jobs.seal_tail());
    ASSERT(!jobs.pending());
    std::string result;
    const auto complete = jobs.assemble([&](std::string_view text) {
      result += text;
      return yx::ok();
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
      std::filesystem::temp_directory_path() / ("asryx-jobs-test-" + std::to_string(::getpid()));
  std::filesystem::create_directory(dir);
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
  std::filesystem::remove_all(dir);
}
} // namespace

void run_test_stream_jobs()
{
  _out_of_order();
  _exhausted_job_preserves_other_chunks();
  _silence();
  _store();
  std::cout << "test_stream_jobs passed\n";
}

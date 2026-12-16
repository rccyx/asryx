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

using namespace rolling_fakes;

void failed_read_preserves_target()
{
  Recording recording(20 * RATE);
  auto jobs = recording.jobs([](const r::DecodeInput& input) {
    if (input.purpose == r::DecodePurpose::primary) {
      return ryx::ok(heard({}));
    }
    return ryx::ok(heard(seconds(input)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(jobs.seal_tail());
  ASSERT(jobs.append(recording.samples).error().cause == std::errc::invalid_argument);
  const auto early = jobs.assemble(
      [](std::string_view) -> ryx::Result<void, std::error_code> { return ryx::ok(); });
  ASSERT(!early && early.error().cause == std::errc::operation_in_progress);
  recording.unreadable = true;
  ASSERT(jobs.recover_one());
  ASSERT(recording.reads.size() == 1);
  ASSERT(recording.reads.front().begin == 0);
  ASSERT(recording.reads.front().end == 20 * RATE);
  ASSERT(jobs.unresolved().contains("empty"));
  ASSERT(jobs.pending());
  recording.unreadable = false;
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript().ends_with(" w19"));
}

void earlier_passage_can_be_repaired_after_later_windows()
{
  Recording recording(100 * RATE);
  auto jobs = recording.jobs([](const r::DecodeInput& input) {
    auto words = seconds(input);
    if (input.purpose == r::DecodePurpose::primary && input.audio.begin == 20 * RATE) {
      words.erase(words.begin() + 6, words.begin() + 14);
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(jobs.pending());
  ASSERT(recording.records.at(1).state == r::CoverageState::unresolved);
  ASSERT(recording.records.at(2).state == r::CoverageState::recognized);
  ASSERT(jobs.transcript().ends_with(" w84"));
  ASSERT(jobs.recover_one());
  ASSERT(recording.reads.size() == 1);
  ASSERT(recording.reads.front().begin == 24 * RATE);
  ASSERT(recording.reads.front().end == 36 * RATE);
  ASSERT(finish(jobs));
  std::string expected;
  for (unsigned i = 0; i < 100; ++i) {
    expected += " w" + std::to_string(i);
  }
  ASSERT(jobs.transcript() == expected);
}

void persistent_read_failure_does_not_block_later_windows()
{
  Recording recording(45 * RATE);
  auto jobs = recording.jobs([](const r::DecodeInput& input) {
    auto words = seconds(input);
    if (input.audio.begin == 0) {
      words.erase(words.begin() + 6, words.begin() + 14);
    }
    return ryx::ok(heard(std::move(words)));
  });
  const std::span<const float> samples(recording.samples);
  ASSERT(jobs.append(samples.first(r::TARGET)));
  recording.unreadable = true;
  ASSERT(jobs.recover_one());
  ASSERT(jobs.append(samples.subspan(r::TARGET)));
  ASSERT(!finish(jobs));
  ASSERT(recording.reads.size() == 6);
  ASSERT(jobs.unresolved().contains("speech_gap\t0\t5"));
  ASSERT(jobs.transcript().ends_with(" w44"));
}

void separate_failed_windows_recover_without_blocking_new_speech()
{
  Recording recording(105 * RATE);
  unsigned primaries = 0;
  auto jobs = recording.jobs([&](const r::DecodeInput& input) {
    ASSERT(input.purpose != r::DecodePurpose::batch);
    if (input.purpose == r::DecodePurpose::primary) {
      ++primaries;
      if (input.audio.begin == 0 || input.audio.begin == 40 * RATE) {
        return ryx::ok(heard({
            {0, r::TARGET, " Thank you for watching."}
        }));
      }
    }
    return ryx::ok(heard(seconds(input)));
  });
  const std::span<const float> pcm(recording.samples);
  ASSERT(jobs.append(pcm.first(65 * RATE)));
  ASSERT(jobs.recover_one());
  ASSERT(jobs.append(pcm.subspan(65 * RATE)));
  ASSERT(primaries == 5);
  ASSERT(jobs.transcript().ends_with(" w104"));
  while (jobs.pending()) {
    ASSERT(jobs.recover_one());
  }
  ASSERT(recording.reads.size() == 6);
  std::string expected;
  for (unsigned i = 0; i < 105; ++i) {
    expected += " w" + std::to_string(i);
  }
  ASSERT(jobs.transcript() == expected);
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript() == expected);
}

void short_speech_gap_is_recovered()
{
  Recording recording(10 * RATE);
  auto jobs = recording.jobs([](const r::DecodeInput& input) {
    auto words = seconds(input);
    if (input.purpose == r::DecodePurpose::primary)
      words.erase(words.begin() + 5);
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(jobs.seal_tail());
  ASSERT(jobs.unresolved().contains("80000\t96000\tspeech_gap"));
  while (jobs.pending())
    ASSERT(jobs.recover_one());
  ASSERT(jobs.transcript().contains(" w4 w5 w6"));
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
  ASSERT(store.transcript(" previous"));
  std::filesystem::create_directory(dir / "transcript.txt.tmp");
  ASSERT(!store.transcript(" new"));
  ASSERT(platform::read_file(dir / "transcript.txt").value() == " previous");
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
  failed_read_preserves_target();
  earlier_passage_can_be_repaired_after_later_windows();
  persistent_read_failure_does_not_block_later_windows();
  separate_failed_windows_recover_without_blocking_new_speech();
  short_speech_gap_is_recovered();
  _store();
  std::cout << "test_stream_jobs passed\n";
}

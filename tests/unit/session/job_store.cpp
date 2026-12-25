#include "runtime/stream/job_store.hpp"

#include "harness/home.hpp"
#include "platform/fs.hpp"

#include <filesystem>
#include <fstream>
#include <libassert/assert.hpp>
#include <system_error>

namespace {

namespace rolling = engine::transcription::rolling;
using runtime::stream::worker::JobStore;

rolling::Job one_second_job()
{
  return {
      .id = 0,
      .begin = 0,
      .end = rolling::RATE,
      .attempt = 1,
      .state = rolling::CoverageState::recognized,
      .words = {{0, rolling::RATE, " a \"quoted\" word\n", {}, true, 0.9F}},
      .speech = {.end = rolling::RATE, .seconds = 1.0, .intervals = {{0, rolling::RATE}}}
  };
}

void saved_job_loads_back_unchanged()
{
  const harness::TemporaryHome home;
  const JobStore store(".");
  const auto job = one_second_job();
  ASSERT(store.save(job));
  const auto loaded = store.load(0).value();
  ASSERT(loaded.words.front().text == job.words.front().text);
  ASSERT(loaded.words.front().confidence == job.words.front().confidence);
  ASSERT(loaded.speech.intervals.size() == 1);
}

void later_attempt_replaces_the_saved_one()
{
  const harness::TemporaryHome home;
  const JobStore store(".");
  auto job = one_second_job();
  ASSERT(store.save(job));
  job.attempt = 2;
  ASSERT(store.save(job));
  const auto loaded = store.load(0);
  ASSERT(loaded);
  ASSERT(loaded->attempt == 2);
}

void failed_transcript_write_keeps_the_previous_text()
{
  const harness::TemporaryHome home;
  const JobStore store(".");
  ASSERT(store.transcript(" previous"));
  std::filesystem::create_directory("transcript.txt.tmp");
  ASSERT(!store.transcript(" new"));
  ASSERT(platform::read_file("transcript.txt").value() == " previous");
}

void coverage_short_of_the_recording_is_refused()
{
  const harness::TemporaryHome home;
  const JobStore store(".");
  ASSERT(store.save(one_second_job()));
  ASSERT(store.write_coverage(1, 2 * rolling::RATE).error().cause == std::errc::bad_message);
}

void corrupt_job_is_refused()
{
  const harness::TemporaryHome home;
  std::ofstream("chunk-0.txt") << "not a job";
  ASSERT(JobStore(".").load(0).error() == std::errc::bad_message);
}

void missing_job_keeps_its_errno()
{
  const harness::TemporaryHome home;
  ASSERT(JobStore(".").load(7).error() == std::errc::no_such_file_or_directory);
}

} // namespace

int main()
{
  saved_job_loads_back_unchanged();
  later_attempt_replaces_the_saved_one();
  failed_transcript_write_keeps_the_previous_text();
  coverage_short_of_the_recording_is_refused();
  corrupt_job_is_refused();
  missing_job_keeps_its_errno();
}

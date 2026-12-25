#include "rolling/recording.hpp"

namespace {

using namespace rolling_test;

void failed_read_preserves_target()
{
  Recording recording(20 * r::RATE);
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
  ASSERT(recording.reads.front().end == 20 * r::RATE);
  ASSERT(jobs.unresolved().contains("empty"));
  ASSERT(jobs.pending());
  recording.unreadable = false;
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript().ends_with(" w19"));
}

void persistent_read_failure_does_not_block_later_windows()
{
  Recording recording(45 * r::RATE);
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
  ASSERT(recording.reads.size() == 3);
  ASSERT(jobs.unresolved().contains("speech_gap\t0\t3"));
  ASSERT(jobs.transcript().ends_with(" w44"));
}

} // namespace

int main()
{
  failed_read_preserves_target();
  persistent_read_failure_does_not_block_later_windows();
}

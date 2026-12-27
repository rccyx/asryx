#include "rolling/recording.hpp"

namespace {

using namespace rolling_test;

void localized_retry_fills_missing_middle()
{
  Recording recording(45 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    if (input.purpose == r::DecodePurpose::primary) {
      std::erase_if(words, [&](const r::Word& word) {
        const auto pos = word.begin + input.audio.begin;
        return pos >= 8 * r::RATE && pos < 15 * r::RATE;
      });
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript().contains(" w7 w8 w9 w10 w11 w12 w13 w14 w15"));
  ASSERT(jobs.transcript().ends_with(" w44"));
}

void earlier_passage_can_be_repaired_after_later_windows()
{
  Recording recording(100 * r::RATE);
  auto jobs = recording.jobs([](const r::DecodeInput& input) {
    auto words = seconds(input);
    if (input.purpose == r::DecodePurpose::primary && input.audio.begin == 20 * r::RATE) {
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
  ASSERT(recording.reads.front().begin == 24 * r::RATE);
  ASSERT(recording.reads.front().end == 34 * r::RATE);
  ASSERT(finish(jobs));
  std::string expected;
  for (unsigned i = 0; i < 100; ++i) {
    expected += " w" + std::to_string(i);
  }
  ASSERT(jobs.transcript() == expected);
}

void separate_failed_windows_recover_without_blocking_new_speech()
{
  Recording recording(105 * r::RATE);
  unsigned primaries = 0;
  auto jobs = recording.jobs([&](const r::DecodeInput& input) {
    ASSERT(input.purpose != r::DecodePurpose::batch);
    if (input.purpose == r::DecodePurpose::primary) {
      ++primaries;
      if (input.audio.begin == 0 || input.audio.begin == 40 * r::RATE) {
        return ryx::ok(heard({
            {0, r::TARGET, " Thank you for watching."}
        }));
      }
    }
    return ryx::ok(heard(seconds(input)));
  });
  const std::span<const float> pcm(recording.samples);
  ASSERT(jobs.append(pcm.first(65 * r::RATE)));
  ASSERT(jobs.recover_one());
  ASSERT(jobs.append(pcm.subspan(65 * r::RATE)));
  ASSERT(primaries == 5);
  ASSERT(jobs.transcript().ends_with(" w104"));
  while (jobs.pending()) {
    ASSERT(jobs.recover_one());
  }
  ASSERT(recording.reads.size() == 2);
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript().contains(" w1 w2 w3"));
  ASSERT(jobs.transcript().contains(" w41 w42 w43"));
  ASSERT(jobs.transcript().ends_with(" w104"));
  ASSERT(!jobs.transcript().contains("Thank you"));
}

} // namespace

int main()
{
  localized_retry_fills_missing_middle();
  earlier_passage_can_be_repaired_after_later_windows();
  separate_failed_windows_recover_without_blocking_new_speech();
}

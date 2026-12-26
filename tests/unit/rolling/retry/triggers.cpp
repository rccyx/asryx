#include "rolling/recording.hpp"

namespace {

using namespace rolling_test;

void punctuation_recovers_during_capture()
{
  Recording recording(r::TARGET);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    if (input.purpose == r::DecodePurpose::primary) {
      return ryx::ok(heard({
          {0, r::TARGET, ","}
      }));
    }
    return ryx::ok(heard(seconds(input)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(jobs.pending());
  ASSERT(jobs.transcript().empty());
  ASSERT(jobs.recover_one());
  ASSERT(!jobs.pending());
  ASSERT(jobs.transcript().ends_with(" w24"));
  ASSERT(finish(jobs));
}

void sparse_output_recovers_once()
{
  Recording recording(20 * r::RATE);
  unsigned retries = 0;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    if (input.purpose == r::DecodePurpose::primary) {
      return ryx::ok(heard({
          {0, 20 * r::RATE, " Welcome welcome"}
      }));
    }
    ++retries;
    return ryx::ok(heard(seconds(input)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(retries == 1);
  ASSERT(jobs.transcript().contains(" w1 w2 w3"));
  ASSERT(jobs.transcript().ends_with(" w19"));
}

void thank_you_over_long_speech_is_replaced_by_the_retry()
{
  Recording recording(10 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    if (input.purpose == r::DecodePurpose::primary) {
      return ryx::ok(heard({
          {0, 10 * r::RATE, " Thank you."}
      }));
    }
    return ryx::ok(heard(seconds(input)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript() == " w0 w1 w2 w3 w4 w5 w6 w7 w8 w9");
}

void ordinary_thank_you_needs_no_retry()
{
  Recording recording(r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    ASSERT(input.purpose == r::DecodePurpose::primary);
    return ryx::ok(heard({
        {0, r::RATE, " Thank you."}
    }));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript() == " Thank you.");
}

void short_timestamp_gap_does_not_trigger_recovery()
{
  Recording recording(10 * r::RATE);
  auto jobs = recording.jobs([](const r::DecodeInput& input) {
    auto words = seconds(input);
    if (input.purpose == r::DecodePurpose::primary)
      words.erase(words.begin() + 5);
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(jobs.seal_tail());
  ASSERT(!jobs.pending());
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript().contains(" w4 w6"));
}

void corrupt_word_timings_keep_segment_text()
{
  Recording recording(5 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    if (input.purpose == r::DecodePurpose::primary) {
      return ryx::ok(r::Hypothesis{.words = {{r::TARGET, 0, " incomplete"}},
                                   .original = " original text survives"});
    }
    return ryx::ok(heard({}));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript() == " original text survives");
}

} // namespace

int main()
{
  punctuation_recovers_during_capture();
  sparse_output_recovers_once();
  thank_you_over_long_speech_is_replaced_by_the_retry();
  ordinary_thank_you_needs_no_retry();
  short_timestamp_gap_does_not_trigger_recovery();
  corrupt_word_timings_keep_segment_text();
}

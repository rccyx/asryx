#include "tests/rolling_fakes.hpp"
#include "tests/tests.hpp"

#include <iostream>
#include <limits>

namespace {
using namespace rolling_fakes;

void valid_short_word_passes_once()
{
  Recording recording(r::RATE / 2);
  unsigned calls = 0;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    ++calls;
    return ryx::ok(heard({
        {0, input.samples.size(), " yes"}
    }));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(calls == 0);
  ASSERT(finish(jobs));
  ASSERT(calls == 1);
  ASSERT(jobs.transcript() == " yes");
}

void missing_tail_remains_visible_after_failed_recovery()
{
  Recording recording(31 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    std::erase_if(words,
                  [&](const r::Word& word) { return word.begin + input.audio.begin >= r::TARGET; });
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.unresolved().contains("400000\t496000"));
  ASSERT(jobs.transcript().ends_with(" w24"));
}

void corrupt_word_timings_keep_segment_text()
{
  Recording recording(14 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    if (input.purpose == r::DecodePurpose::primary) {
      return ryx::ok(r::Hypothesis{.words = {{r::TARGET, 0, " incomplete"}},
                                   .original = " original text survives"});
    }
    return ryx::ok(heard({}));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.transcript() == " original text survives");
}

void suspicious_repetition_stays_repairable()
{
  Recording recording(20 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    for (auto& word : words) {
      word.text = " repeat";
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.unresolved().contains("repetition"));
  ASSERT(engine::transcription::vad::content_units(jobs.transcript()) == 20);
}

void vad_consumes_each_sample_once_independent_of_window_overlap()
{
  Recording recording(470 * r::RATE + 107);
  std::size_t observed = 0;
  auto jobs = recording.jobs([](r::DecodeInput input) { return ryx::ok(heard(seconds(input))); },
                             [&](std::span<const float> audio) {
                               observed += audio.size();
                               return speech(audio);
                             });
  for (std::size_t pos = 0; pos < recording.samples.size();) {
    const auto size = std::min<std::size_t>(2357, recording.samples.size() - pos);
    ASSERT(jobs.append(std::span<const float>(recording.samples).subspan(pos, size)));
    pos += size;
  }
  ASSERT(finish(jobs));
  ASSERT(observed == recording.samples.size());
  ASSERT(jobs.transcript().ends_with(" w468 w469 w470"));
}

} // namespace

void run_test_stream_coverage()
{
  valid_short_word_passes_once();
  missing_tail_remains_visible_after_failed_recovery();
  corrupt_word_timings_keep_segment_text();
  suspicious_repetition_stays_repairable();
  vad_consumes_each_sample_once_independent_of_window_overlap();
  std::cout << "test_stream_coverage passed\n";
}

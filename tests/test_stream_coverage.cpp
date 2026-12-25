#include "tests/rolling_fakes.hpp"
#include "tests/tests.hpp"

#include <iostream>
#include <vector>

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
  Recording recording(29 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    std::erase_if(words,
                  [&](const r::Word& word) { return word.begin + input.audio.begin >= r::TARGET; });
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.unresolved().contains("400000\t464000"));
  ASSERT(jobs.transcript().ends_with(" w24"));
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

void loop_every_retry_repeats_is_dropped_and_reported()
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
  ASSERT(jobs.transcript().empty());
  ASSERT(jobs.unresolved().starts_with("0\t320000\t"));
}

void vad_consumes_each_sample_once_independent_of_window_overlap()
{
  Recording recording((470 * r::RATE) + 107);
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

void split_retry_saves_the_half_that_does_not_loop()
{
  // speech, a pause at 12 to 13 seconds, then speech whisper always loops on
  Recording recording(24 * r::RATE);
  std::vector<r::Range> halves;
  auto jobs = recording.jobs(
      [&](r::DecodeInput input) {
        auto words = seconds(input);
        if (input.purpose == r::DecodePurpose::split) {
          halves.push_back(input.audio);
        }
        if (input.audio.end > 13 * r::RATE) {
          for (std::uint64_t i = 0; i < 10; ++i) {
            words.push_back({input.samples.size() - 10 + i, input.samples.size(), " x"});
          }
          for (auto& word : words) {
            word.text = " again";
          }
        }
        return ryx::ok(heard(std::move(words)));
      },
      [at = std::uint64_t{0}](std::span<const float> pcm) mutable {
        r::Speech found{.end = 0, .seconds = 0};
        for (std::uint64_t i = 0; i < pcm.size(); ++i, ++at) {
          if (at >= 12 * r::RATE && at < 13 * r::RATE) {
            continue;
          }
          if (found.intervals.empty() || found.intervals.back().end != i) {
            found.intervals.push_back({i, i});
          }
          found.intervals.back().end = i + 1;
        }
        return found;
      });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(halves.size() == 2);
  ASSERT(halves[0].end == halves[1].begin);
  ASSERT(halves[0].end > 12 * r::RATE && halves[0].end < 13 * r::RATE);
  ASSERT(jobs.transcript().starts_with(" w0 w1 w2"));
  ASSERT(!jobs.transcript().contains("again"));
}

} // namespace

void run_test_stream_coverage()
{
  split_retry_saves_the_half_that_does_not_loop();
  valid_short_word_passes_once();
  missing_tail_remains_visible_after_failed_recovery();
  corrupt_word_timings_keep_segment_text();
  loop_every_retry_repeats_is_dropped_and_reported();
  vad_consumes_each_sample_once_independent_of_window_overlap();
  std::cout << "test_stream_coverage passed\n";
}

#include "engine/transcription/rolling/reconcile.hpp"
#include "tests/rolling_fakes.hpp"
#include "tests/tests.hpp"

#include <iostream>

namespace {
using namespace rolling_fakes;

void three_hours_preserve_repetitions_and_the_final_word()
{
  const auto rate = r::RATE;
  Recording recording(rate);
  unsigned calls = 0;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    ++calls;
    ASSERT(input.purpose == r::DecodePurpose::primary);
    ASSERT(input.audio.begin == 20 * rate * (calls - 1));
    auto words = seconds(input);
    for (auto& word : words) {
      if (((input.audio.begin + word.begin) / rate) % 4 < 2) {
        word.text = " go";
      }
    }
    return ryx::ok(heard(std::move(words)));
  });
  std::string expected;
  for (unsigned i = 0; i < 10800; ++i) {
    ASSERT(jobs.append(recording.samples));
    expected += i % 4 < 2 ? " go" : " w" + std::to_string(i);
  }
  ASSERT(calls == 539);
  ASSERT(finish(jobs));
  ASSERT(calls == 540);
  ASSERT(jobs.audio_end() == 10800 * rate);
  ASSERT(jobs.transcript() == expected);
}

void final_suffix_keeps_real_context()
{
  Recording recording(r::TARGET + 1);
  unsigned calls = 0;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    if (++calls == 2) {
      ASSERT(input.samples.size() == r::OVERLAP + 1);
    }
    return ryx::ok(heard(seconds(input)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(calls == 1);
  ASSERT(finish(jobs));
  ASSERT(calls == 2);
  ASSERT(jobs.transcript().ends_with(" w24 w25"));
}

void different_readings_at_a_cut_preserve_both()
{
  Recording recording(45 * r::RATE);
  unsigned replays = 0;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    auto words = seconds(input);
    if (input.audio.begin == 0) {
      words.back().text = " w24s";
    }
    if (input.purpose != r::DecodePurpose::primary) {
      ++replays;
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(replays > 0);
  ASSERT(jobs.transcript().contains(" w24s"));
  ASSERT(jobs.transcript().contains(" w24 w25"));
}

void replay_must_not_omit_a_word_between_anchors()
{
  Recording recording(45 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    if (input.audio.begin == 0 && input.purpose == r::DecodePurpose::primary) {
      words.insert(words.begin() + 22, {22 * r::RATE, (22 * r::RATE) + 1000, " not"});
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.transcript().contains(" w21 not w22"));
  ASSERT(jobs.unresolved().contains("boundary"));
}

void separate_occurrences_of_a_phrase_survive()
{
  const r::Job left{
      .id = 0,
      .begin = 0,
      .end = r::TARGET,
      .words = {{330000, 337000, " say"}, {337000, 348000, " again"}}
  };
  const r::Job right{
      .id = 1,
      .begin = 320000,
      .end = 720000,
      .words = {{350000, 357000, " say"}, {357000, 368000, " again"}}
  };
  const auto joined = r::reconcile({left, right});
  ASSERT(joined.trim_left == 0 && joined.skip_right == 0);
}

void repeated_single_word_needs_more_evidence()
{
  const r::Job left{.id = 0, .begin = 0, .end = r::TARGET, .words = {{340000, 344000, " yes"}}};
  const r::Job right{.id = 1, .begin = 320000, .end = 720000, .words = {{345000, 349000, " yes"}}};
  const auto join = r::reconcile({left, right});
  ASSERT(join.disputed);
  ASSERT(join.skip_right == 0);
}

void coarse_timing_preserves_distinct_suffix()
{
  r::Job left{.id = 0, .begin = 0, .end = r::TARGET};
  r::Job right{.id = 1, .begin = 320000, .end = 720000};
  for (const auto* word : {" your", " country", " can", " do"}) {
    left.words.push_back({320000, 400000, word, {}, false});
    right.words.push_back({320000, 480000, word, {}, false});
  }
  right.words.push_back({320000, 480000, " more", {}, false});
  const auto join = r::reconcile({left, right});
  ASSERT(join.disputed);
  ASSERT(join.skip_right == 0);
  ASSERT(join.trim_left == 0);
}

void replay_keeps_negation_between_matching_phrases()
{
  Recording recording(45 * r::RATE);
  unsigned replays = 0;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    auto words = seconds(input);
    if (input.purpose != r::DecodePurpose::primary) {
      ++replays;
      ASSERT(input.audio.begin < 20 * r::RATE && input.audio.end > 25 * r::RATE);
    }
    if (input.audio.begin != 0) {
      const auto at = (22 * r::RATE - input.audio.begin) / r::RATE;
      words.insert(words.begin() + static_cast<std::ptrdiff_t>(at),
                   {at * r::RATE, (at * r::RATE) + 1000, " not"});
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(jobs.pending());
  ASSERT(jobs.recover_one());
  ASSERT(replays == 1);
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript().contains(" w20 w21 not w22 w23 w24 w25"));
}

} // namespace

void run_test_stream()
{
  three_hours_preserve_repetitions_and_the_final_word();
  final_suffix_keeps_real_context();
  replay_must_not_omit_a_word_between_anchors();
  separate_occurrences_of_a_phrase_survive();
  repeated_single_word_needs_more_evidence();
  different_readings_at_a_cut_preserve_both();
  coarse_timing_preserves_distinct_suffix();
  replay_keeps_negation_between_matching_phrases();
  std::cout << "test_stream passed\n";
}

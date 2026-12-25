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
  ASSERT(finish(jobs));
  ASSERT(replays == 0);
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
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript().contains(" w21 not w22"));
  ASSERT(jobs.unresolved().empty());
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
  ASSERT(joined.skip_right == 0);
}

void repeated_single_word_needs_more_evidence()
{
  const r::Job left{.id = 0, .begin = 0, .end = r::TARGET, .words = {{340000, 344000, " yes"}}};
  const r::Job right{.id = 1, .begin = 320000, .end = 720000, .words = {{345000, 349000, " yes"}}};
  const auto join = r::reconcile({left, right});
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
  // the shared words appear once and the new one stays
  const auto join = r::reconcile({left, right});
  ASSERT(join.skip_right == 4 && join.drop_left == 0);
}

void overlap_heard_differently_is_written_once()
{
  Recording recording(45 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    // whisper rarely repeats its own punctuation, timing or every word
    if (input.audio.begin != 0) {
      words[0].text = " uh";
      words[1].text += ",";
      words[2].begin += r::RATE / 2;
      words[3].text = " W23.";
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript().contains(" w19 w20 w21 w22 w23 w24 w25 w26"));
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
  ASSERT(!jobs.pending());
  ASSERT(replays == 0);
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript().contains(" w20 w21 not w22 w23 w24 w25"));
}

r::Speech loud(std::span<const float> pcm)
{
  r::Speech heard{.end = 0, .seconds = 0};
  for (std::size_t i = 0; i < pcm.size(); ++i) {
    if (pcm[i] == 0.0F) {
      continue;
    }
    if (heard.intervals.empty() || heard.intervals.back().end != i) {
      heard.intervals.push_back({i, i});
    }
    heard.intervals.back().end = i + 1;
    heard.end = i + 1;
  }
  return heard;
}

std::vector<r::Range> windows(Recording& recording, std::size_t step)
{
  std::vector<r::Range> cuts;
  auto jobs = recording.jobs(
      [&](r::DecodeInput input) {
        cuts.push_back(input.audio);
        return ryx::ok(heard({
            {0, input.samples.size(), " word"}
        }));
      },
      loud);
  for (std::size_t at = 0; at < recording.samples.size(); at += step) {
    const auto size = std::min(step, recording.samples.size() - at);
    ASSERT(jobs.append(std::span<const float>(recording.samples).subspan(at, size)));
  }
  ASSERT(jobs.seal_tail());
  return cuts;
}

void windows_end_in_a_pause_when_there_is_one()
{
  Recording recording(50 * r::RATE);
  // too early, too short, then a usable one
  for (const auto& [begin, end] :
       {
           std::pair{8.0,  9.0  },
           {16.0, 16.25},
           {18.0, 18.5 }
  })
  {
    std::fill(recording.samples.begin() + static_cast<std::ptrdiff_t>(begin * r::RATE),
              recording.samples.begin() + static_cast<std::ptrdiff_t>(end * r::RATE), 0.0F);
  }
  const auto cuts = windows(recording, 1000);
  ASSERT(cuts.size() == 3);
  ASSERT(cuts[0].end > 18 * r::RATE && cuts[0].end < 19 * r::RATE - (r::RATE / 2));
  // a pause cut shares nothing, a cut through speech keeps the overlap
  ASSERT(cuts[1].begin == cuts[0].end);
  ASSERT(cuts[1].end == cuts[1].begin + r::TARGET);
  ASSERT(cuts[2].begin == cuts[1].end - r::OVERLAP);
  ASSERT(cuts[2].end == recording.samples.size());

  // how capture batches the audio can't move the cuts
  const auto whole = windows(recording, recording.samples.size());
  ASSERT(std::ranges::equal(cuts, whole, [](r::Range left, r::Range right) {
    return left.begin == right.begin && left.end == right.end;
  }));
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
  overlap_heard_differently_is_written_once();
  replay_keeps_negation_between_matching_phrases();
  windows_end_in_a_pause_when_there_is_one();
  std::cout << "test_stream passed\n";
}

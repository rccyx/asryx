#include "rolling/recording.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace {

using namespace rolling_test;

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
  ASSERT(cuts[0].end > 18 * r::RATE && cuts[0].end < (19 * r::RATE) - (r::RATE / 2));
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

} // namespace

int main()
{
  windows_end_in_a_pause_when_there_is_one();
  three_hours_preserve_repetitions_and_the_final_word();
  final_suffix_keeps_real_context();
  valid_short_word_passes_once();
  vad_consumes_each_sample_once_independent_of_window_overlap();
}

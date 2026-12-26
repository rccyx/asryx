#include "rolling/recording.hpp"

#include <algorithm>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace rolling_test;

void no_two_attempts_repeat_the_same_decode()
{
  Recording recording(80 * r::RATE);
  std::vector<std::tuple<r::DecodePurpose, std::uint64_t, std::uint64_t>> tried;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    if (input.purpose != r::DecodePurpose::primary) {
      tried.emplace_back(input.purpose, input.audio.begin, input.audio.end);
      return ryx::ok(heard({}));
    }
    return ryx::ok(heard(input.audio.begin == 20 * r::RATE ? r::Words{} : seconds(input)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  // the split attempt decodes both halves
  ASSERT(tried.size() == 4);
  std::ranges::sort(tried);
  ASSERT(std::ranges::adjacent_find(tried) == tried.end());
}

void first_usable_retry_is_accepted()
{
  Recording recording(20 * r::RATE);
  unsigned retry = 0;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    if (input.purpose == r::DecodePurpose::primary || input.purpose == r::DecodePurpose::batch) {
      return ryx::ok(heard({}));
    }
    auto words = seconds(input);
    ++retry;
    for (auto& word : words) {
      word.text += std::to_string(retry);
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(retry == 1);
  ASSERT(jobs.unresolved().empty());
}

constexpr r::Range PAUSE{12 * r::RATE, 13 * r::RATE};

r::Hypothesis loop_after_the_pause(const r::DecodeInput& input)
{
  auto words = seconds(input);
  if (input.audio.end <= PAUSE.end) {
    return heard(std::move(words));
  }
  words.resize(words.size() + 10, {input.samples.size() - 1, input.samples.size(), ""});
  for (auto& word : words) {
    word.text = " again";
  }
  return heard(std::move(words));
}

r::Speech speech_around_the_pause(r::Range audio)
{
  r::Speech found{.end = 0, .seconds = 0};
  for (const auto& spoken :
       {
           r::Range{0,         PAUSE.begin },
           r::Range{PAUSE.end, 24 * r::RATE}
  })
  {
    const auto begin = std::max(spoken.begin, audio.begin);
    const auto end = std::min(spoken.end, audio.end);
    if (begin < end) {
      found.intervals.push_back({begin - audio.begin, end - audio.begin});
    }
  }
  return found;
}

void split_retry_saves_the_half_that_does_not_loop()
{
  Recording recording(24 * r::RATE);
  std::vector<r::Range> halves;
  auto jobs = recording.jobs(
      [&](r::DecodeInput input) {
        if (input.purpose == r::DecodePurpose::split) {
          halves.push_back(input.audio);
        }
        return ryx::ok(loop_after_the_pause(input));
      },
      [at = std::uint64_t{0}](std::span<const float> pcm) mutable {
        const auto begin = std::exchange(at, at + pcm.size());
        return speech_around_the_pause({begin, at});
      });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(halves.size() == 2);
  ASSERT(halves[0].end == halves[1].begin);
  ASSERT(halves[0].end > PAUSE.begin && halves[0].end < PAUSE.end);
  ASSERT(jobs.transcript().starts_with(" w0 w1 w2"));
  ASSERT(!jobs.transcript().contains("again"));
}

void most_confident_failed_attempt_is_kept()
{
  Recording recording(5 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    const bool beam = input.purpose == r::DecodePurpose::beam;
    auto words = seconds(input);
    for (auto& word : words) {
      word.text += beam ? "b" : "";
      word.confidence = beam ? 0.5F : 0.3F;
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.transcript() == " w0b w1b w2b w3b w4b");
}

void cancel_stops_immediately()
{
  Recording recording(r::TARGET);
  auto jobs = recording.jobs([](r::DecodeInput) -> Decoded {
    return ryx::err(std::make_error_code(std::errc::operation_canceled));
  });
  const auto failed = jobs.append(recording.samples);
  ASSERT(!failed);
  ASSERT(failed.error().cause == std::errc::operation_canceled);
  ASSERT(!jobs.pending());
}

} // namespace

int main()
{
  no_two_attempts_repeat_the_same_decode();
  first_usable_retry_is_accepted();
  split_retry_saves_the_half_that_does_not_loop();
  most_confident_failed_attempt_is_kept();
  cancel_stops_immediately();
}

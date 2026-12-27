#ifndef ASRYX_TESTS_ROLLING_RECORDING_HPP
#define ASRYX_TESTS_ROLLING_RECORDING_HPP

#include "engine/transcription/rolling/jobs.hpp"

#include <algorithm>
#include <libassert/assert.hpp>
#include <map>
#include <utility>

namespace rolling_test {
namespace r = engine::transcription::rolling;
using Decoded = ryx::Result<r::Hypothesis, std::error_code>;

inline r::Hypothesis heard(r::Words words)
{
  return {.words = std::move(words)};
}

inline r::Speech speech(std::span<const float> audio)
{
  return {.end = audio.size(),
          .seconds = static_cast<double>(audio.size()) / r::RATE,
          .intervals = {{0, audio.size()}}};
}

inline r::Words seconds(const r::DecodeInput& input)
{
  r::Words words;
  for (std::uint64_t begin = 0; begin < input.samples.size(); begin += r::RATE) {
    const auto second = (input.audio.begin + begin) / r::RATE;
    words.push_back(
        {begin, std::min(begin + r::RATE, input.samples.size()), " w" + std::to_string(second)});
  }
  return words;
}

struct Recording
{
  std::vector<float> samples;
  std::map<std::uint64_t, r::Job> records;
  std::vector<r::Range> reads;
  bool unreadable = false;

  explicit Recording(std::uint64_t length)
      : samples(length, 0.1F)
  {
  }

  r::Jobs jobs(r::Decode decode, r::Inspect inspect = speech)
  {
    return r::Jobs(
        {.decode = std::move(decode),
         .inspect = std::move(inspect),
         .read = [this](r::Range audio) -> ryx::Result<std::vector<float>, std::error_code> {
           reads.push_back(audio);
           if (unreadable) {
             return ryx::err(std::make_error_code(std::errc::io_error));
           }
           ASSERT(audio.end <= samples.size());
           const auto pcm =
               std::span<const float>(samples).subspan(audio.begin, audio.end - audio.begin);
           return ryx::ok(std::vector<float>(pcm.begin(), pcm.end()));
         },
         .save =
             [this](const r::Job& job) {
               records[job.id] = job;
               return ryx::ok();
             }});
  }
};

inline bool finish(r::Jobs& jobs)
{
  ASSERT(jobs.seal_tail());
  while (jobs.pending()) {
    ASSERT(jobs.recover_one());
  }
  const auto assembled = jobs.assemble(
      [](std::string_view) -> ryx::Result<void, std::error_code> { return ryx::ok(); });
  ASSERT(assembled);
  return *assembled;
}
} // namespace rolling_test
#endif

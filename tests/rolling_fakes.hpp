#ifndef ASRYX_TESTS_ROLLING_FAKES_HPP
#define ASRYX_TESTS_ROLLING_FAKES_HPP

#include "engine/transcription/rolling/rolling.hpp"

#include <utility>
#include <vector>

namespace rolling_fakes {

// what a fake decoder heard, as a successful inference
inline engine::transcription::rolling::Hypothesis
heard(std::vector<engine::transcription::rolling::Word> words)
{
  return {.words = std::move(words), .inference_failed = false};
}

} // namespace rolling_fakes

#endif // ASRYX_TESTS_ROLLING_FAKES_HPP

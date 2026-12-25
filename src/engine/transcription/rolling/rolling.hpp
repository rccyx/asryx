#ifndef ASRYX_ENGINE_TRANSCRIPTION_ROLLING_HPP
#define ASRYX_ENGINE_TRANSCRIPTION_ROLLING_HPP

#include "engine/transcription/vad/speech.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <ryx/result.hpp>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace engine::transcription::rolling {

inline constexpr std::uint64_t RATE = 16'000;
inline constexpr std::uint64_t TARGET = 25 * RATE;
// shorter windows run whisper more for few extra clean cuts
inline constexpr std::uint64_t SHORTEST = 15 * RATE;
inline constexpr std::uint64_t LIMIT = 30 * RATE;
inline constexpr std::uint64_t OVERLAP = 5 * RATE;

struct Word
{
  std::uint64_t begin = 0;
  std::uint64_t end = 0;
  std::string text;
  std::vector<std::int32_t> tokens{};
  bool timed = true;
  float confidence = 1.0F;
};

struct Speech
{
  std::uint64_t end;
  double seconds;
  std::vector<vad::Interval> intervals{};
  bool uncertain = false;
  bool detector_failed = false;
};

enum class CoverageState
{
  recognized,
  likely_silence,
  unresolved,
};

using Range = vad::Interval;
using Words = std::vector<Word>;

enum class DecodePurpose
{
  primary,
  localized,
  independent,
  beam,
  split,
  greedy_permissive,
  batch,
};

struct Hypothesis
{
  Words words;
  std::string original{};
  std::optional<int> failure{};
};

struct DecodeInput
{
  std::span<const float> samples;
  Range audio;
  DecodePurpose purpose;
};

using Inspect = std::function<Speech(std::span<const float>)>;
using Decode = std::function<ryx::Result<Hypothesis, std::error_code>(DecodeInput)>;

} // namespace engine::transcription::rolling
#endif

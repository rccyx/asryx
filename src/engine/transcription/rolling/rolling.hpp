#ifndef ASRYX_ENGINE_TRANSCRIPTION_ROLLING_HPP
#define ASRYX_ENGINE_TRANSCRIPTION_ROLLING_HPP

#include "error.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::transcription::rolling {

inline constexpr std::uint64_t RATE = 16'000;
inline constexpr std::uint64_t TARGET = 20 * RATE;
inline constexpr std::uint64_t LIMIT = 30 * RATE;
inline constexpr std::uint64_t OVERLAP = 5 * RATE;

struct Word
{
  std::uint64_t begin;
  std::uint64_t end;
  std::string text;
};

struct Speech
{
  std::uint64_t end;
  double seconds;
};

using Inspect = std::function<yx::Result<Speech>(std::span<const float>)>;
using Decode =
    std::function<yx::Result<std::vector<Word>>(std::span<const float>, std::string_view, Speech)>;

class Processor final
{
private:
  Decode _decode;
  Inspect _inspect;
  std::string _base_prompt;
  std::vector<float> _audio;
  std::vector<Word> _pending;
  std::string _committed;
  std::uint64_t _base = 0;
  std::uint64_t _next_check = TARGET;
  bool _sealed = false;

public:
  explicit Processor(Decode decode, Inspect inspect, std::string base_prompt = {});
  yx::Result<void> append(std::span<const float> samples);
  yx::Result<std::string> finish();

private:
  [[nodiscard]] std::string _build_prompt() const;
  yx::Result<void> _seal(Speech speech, bool final);
  void _merge(std::vector<Word> words, bool final);
};

} // namespace engine::transcription::rolling

#endif

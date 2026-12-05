#ifndef ASRYX_ENGINE_TRANSCRIPTION_ROLLING_HPP
#define ASRYX_ENGINE_TRANSCRIPTION_ROLLING_HPP

#include "error.hpp"

#include <cstdint>
#include <deque>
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
  std::vector<std::int32_t> tokens{};
  bool timed = true;
};

struct Speech
{
  std::uint64_t end;
  double seconds;
};

enum class DecodePurpose
{
  primary,
  seam,
  tail_retry,
};

using Standalone = std::function<yx::Result<std::string>(std::span<const float>)>;
using Inspect = std::function<yx::Result<Speech>(std::span<const float>)>;
using Decode = std::function<yx::Result<std::vector<Word>>(
    std::span<const float>, std::span<const std::int32_t>, Speech, DecodePurpose purpose)>;

class Processor final
{
private:
  Decode _decode;
  Inspect _inspect;
  Standalone _standalone;
  std::vector<std::int32_t> _base_prompt;
  struct HistoryWord
  {
    std::size_t bytes;
    std::vector<std::int32_t> tokens;
  };
  std::deque<HistoryWord> _history;
  std::size_t _history_bytes = 0;
  std::size_t _history_tokens = 0;
  std::vector<float> _left_context;
  std::vector<float> _audio;
  std::vector<Word> _pending;
  std::string _committed;
  std::uint64_t _base = 0;
  std::uint64_t _previous_end = 0;
  std::size_t _retained = 0;
  std::uint64_t _next_check = TARGET;
  bool _sealed = false;
  bool _ambiguous = false;
  bool _missing_speech = false;
  bool _unverified_extent = false;

public:
  explicit Processor(Decode decode, Inspect inspect, std::vector<std::int32_t> base_prompt = {},
                     Standalone standalone = {});
  yx::Result<void> append(std::span<const float> samples);
  yx::Result<std::string> finish();
  std::string take_committed();
  [[nodiscard]] std::uint64_t audio_end() const
  {
    return _base + _audio.size();
  }
  [[nodiscard]] bool missing_speech() const
  {
    return _missing_speech;
  }
  [[nodiscard]] bool unverified_extent() const
  {
    return _unverified_extent;
  }
  [[nodiscard]] bool ambiguous() const
  {
    return _ambiguous;
  }

private:
  [[nodiscard]] std::vector<std::int32_t> _build_prompt() const;
  void _commit(const Word& word);
  yx::Result<std::vector<Word>> _decode_words(std::span<const float> audio, std::uint64_t base,
                                              Speech speech,
                                              DecodePurpose purpose = DecodePurpose::primary);
  yx::Result<std::vector<Word>> _recover_tail(std::vector<Word> words, Speech speech);
  yx::Result<void> _seal(Speech speech, bool final);
  yx::Result<void> _merge(std::vector<Word> words, std::uint64_t next_base, bool final);
};

} // namespace engine::transcription::rolling

#endif

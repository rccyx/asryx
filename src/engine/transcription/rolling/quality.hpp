#ifndef ASRYX_ENGINE_TRANSCRIPTION_ROLLING_QUALITY_HPP
#define ASRYX_ENGINE_TRANSCRIPTION_ROLLING_QUALITY_HPP

#include "engine/transcription/rolling/rolling.hpp"

namespace engine::transcription::rolling::recovery {

using Words = std::vector<Word>;

struct Quality
{
  bool lexical = false;
  bool density = false;
  std::vector<vad::Interval> gaps;
  [[nodiscard]] bool valid() const
  {
    return lexical && density && gaps.empty();
  }
};

std::string _text(std::span<const Word> words);
Quality _quality(std::span<const Word> words, const Speech& speech, std::size_t size);
bool _valid(std::span<const Word> words, const Speech& speech, std::size_t size);
Speech _clip_activity(const Speech& speech, std::uint64_t begin, std::uint64_t end);
void _offset(Words& words, std::uint64_t base);

} // namespace engine::transcription::rolling::recovery

#endif

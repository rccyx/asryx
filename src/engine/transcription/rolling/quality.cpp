#include "engine/transcription/rolling/quality.hpp"

#include <algorithm>
#include <cmath>

namespace engine::transcription::rolling {

namespace recovery {

namespace {
constexpr auto MAX_UNCOVERED = 2 * RATE;
constexpr auto GUARD = RATE * 3 / 4;
} // namespace

std::string _text(std::span<const Word> words)
{
  std::string text;
  for (const auto& word : words) {
    text += word.text;
  }
  return text;
}

Quality _quality(std::span<const Word> words, const Speech& speech, std::size_t size)
{
  Quality result;
  const auto text = _text(words);
  if (vad::content_units(text) == 0) {
    return result;
  }
  result.density = speech.intervals.empty() || !vad::looks_suspicious(text, speech.seconds);
  double confidence = 0.0;
  std::size_t count = 0;
  std::vector<vad::Interval> covered;
  std::uint64_t previous_begin = 0;
  for (const auto& word : words) {
    if (word.begin < previous_begin || word.begin > word.end || word.end > size ||
        !std::isfinite(word.confidence) || word.confidence < 0.0F || word.confidence > 1.0F)
    {
      return result;
    }
    previous_begin = word.begin;
    if (vad::content_units(word.text) == 0) {
      continue;
    }
    if (!speech.intervals.empty() &&
        !std::ranges::any_of(speech.intervals,
                             [&](const vad::Interval& interval) {
                               return word.begin < interval.end + GUARD &&
                                      word.end + GUARD > interval.begin;
                             }))
    {
      return result;
    }
    confidence += static_cast<double>(word.confidence);
    ++count;
    if (word.end > word.begin && (word.timed || word.end - word.begin <= 2 * RATE)) {
      covered.push_back({word.begin > GUARD ? word.begin - GUARD : 0,
                         std::min<std::uint64_t>(size, word.end + GUARD)});
    }
  }
  if (count == 0 || confidence / static_cast<double>(count) < 0.25) {
    return result;
  }
  result.lexical = true;
  std::ranges::sort(covered, {}, &vad::Interval::begin);
  for (const auto& interval : speech.intervals) {
    if (interval.end > size || interval.begin >= interval.end) {
      result.lexical = false;
      return result;
    }
    auto cursor = interval.begin;
    std::uint64_t missing = 0;
    std::vector<vad::Interval> gaps;
    for (const auto& extent : covered) {
      if (extent.end <= cursor) {
        continue;
      }
      if (extent.begin >= interval.end) {
        break;
      }
      if (extent.begin > cursor) {
        gaps.push_back({cursor, extent.begin});
        missing += extent.begin - cursor;
      }
      cursor = std::max(cursor, std::min(extent.end, interval.end));
    }
    if (cursor < interval.end) {
      gaps.push_back({cursor, interval.end});
      missing += interval.end - cursor;
    }
    const bool largely_missing = missing >= RATE && missing * 2 > interval.end - interval.begin;
    for (const auto& gap : gaps) {
      if (largely_missing || gap.end - gap.begin >= MAX_UNCOVERED) {
        result.gaps.push_back(gap);
      }
    }
  }
  return result;
}

bool _valid(std::span<const Word> words, const Speech& speech, std::size_t size)
{
  return _quality(words, speech, size).valid();
}

Speech _clip_activity(const Speech& speech, std::uint64_t begin, std::uint64_t end)
{
  Speech activity{.end = 0, .seconds = 0};
  for (const auto& interval : speech.intervals) {
    const auto left = std::max(interval.begin, begin);
    const auto right = std::min(interval.end, end);
    if (right <= left) {
      continue;
    }
    activity.intervals.push_back({left - begin, right - begin});
    activity.end = right - begin;
    activity.seconds += static_cast<double>(right - left) / RATE;
  }
  return activity;
}

void _offset(Words& words, std::uint64_t base)
{
  for (auto& word : words) {
    word.begin += base;
    word.end += base;
  }
}

} // namespace recovery

} // namespace engine::transcription::rolling

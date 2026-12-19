#include "engine/transcription/rolling/quality.hpp"

#include <algorithm>
#include <cmath>

namespace engine::transcription::rolling {

std::string text_of(std::span<const Word> words)
{
  std::string text;
  for (const auto& word : words) {
    text += word.text;
  }
  return text;
}

bool usable(std::span<const Word> words, double seconds)
{
  const auto units = vad::content_units(text_of(words));
  return units != 0 && (seconds < 8.0 || static_cast<double>(units) >= std::floor(seconds / 4.0));
}

namespace {
void _gap(std::vector<Issue>& issues, std::size_t id, Range range)
{
  if (range.end - range.begin >= 3 * RATE) {
    issues.push_back({id, range, "speech_gap"});
  }
}

void _gaps(std::vector<Issue>& issues, const Job& job, Range speech, std::span<const Word> words)
{
  auto cursor = speech.begin;
  for (const auto& word : words) {
    if (word.end <= cursor || word.begin >= speech.end) {
      continue;
    }
    if (word.begin > cursor) {
      _gap(issues, job.id, {cursor, word.begin});
    }
    cursor = std::max(cursor, word.end);
  }
  if (cursor < speech.end) {
    _gap(issues, job.id, {cursor, speech.end});
  }
}
} // namespace

std::vector<Issue> inspect_text(const Job& job, const Hypothesis& decoded)
{
  const Range range{job.begin, job.end};
  if (decoded.failure) {
    return {
        {job.id, range, "whisper_failed"}
    };
  }
  if (job.speech.intervals.empty() && !job.speech.uncertain) {
    return {};
  }
  if (!usable(decoded.words, job.speech.seconds)) {
    return {
        {job.id, range, "empty_or_sparse"}
    };
  }
  // Coarse or unreliable timestamps cannot establish missing speech.
  if (job.speech.uncertain ||
      std::ranges::any_of(decoded.words,
                          [](const Word& word) { return !word.timed || word.end <= word.begin; }))
  {
    return {};
  }
  std::vector<Issue> issues;
  for (const auto& interval : job.speech.intervals) {
    _gaps(issues, job, {job.begin + interval.begin, job.begin + interval.end}, decoded.words);
  }
  return issues;
}

} // namespace engine::transcription::rolling

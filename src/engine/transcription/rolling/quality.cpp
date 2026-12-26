#include "engine/transcription/rolling/quality.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <iostream>
#include <set>
#include <string_view>
#include <utility>

namespace engine::transcription::rolling {
namespace {

// Data driven
// VAD fires this briefly on clicks and breaths
constexpr double SILENT_SECONDS = 0.3;
// a short utterance can be one slow word, so its rate says nothing
constexpr double RATED_SECONDS = 3.0;
// measured over 2967 saved windows of my yaps. It turns out, normal speech stays above 2 words a
// second and 0.6
constexpr double SPARSE_RATE = 0.5;
constexpr double DOUBTFUL_CONFIDENCE = 0.6;
// Whisper stays confident while it loops -> normal speech repeats under 25% of its phrases
constexpr std::size_t LOOP_WORDS = 20;
constexpr double LOOP_UNIQUE_SHARE = 0.6;

bool _silent(const Speech& speech)
{
  return !speech.uncertain && speech.seconds < SILENT_SECONDS;
}

double _confidence(std::span<const Word> words)
{
  double total = 0;
  std::size_t count = 0;
  for (const auto& word : words) {
    if (vad::content_units(word.text) != 0) {
      total += static_cast<double>(word.confidence);
      ++count;
    }
  }
  return count == 0 ? 0 : total / static_cast<double>(count);
}

bool _looping(std::span<const Word> words)
{
  std::vector<std::string> spoken;
  for (const auto& word : words) {
    if (auto text = plain(word.text); !text.empty()) {
      spoken.push_back(std::move(text));
    }
  }
  if (spoken.size() < LOOP_WORDS) {
    return false;
  }
  std::set<std::array<std::string_view, 3>> phrases;
  for (std::size_t i = 2; i < spoken.size(); ++i) {
    phrases.insert({spoken[i - 2], spoken[i - 1], spoken[i]});
  }
  return static_cast<double>(phrases.size()) <
         static_cast<double>(spoken.size() - 2) * LOOP_UNIQUE_SHARE;
}

} // namespace

std::string text_of(std::span<const Word> words)
{
  std::string text;
  for (const auto& word : words) {
    text += word.text;
  }
  return text;
}

bool hallucinated(std::span<const Word> words, double seconds)
{
  const auto units = static_cast<double>(vad::content_units(text_of(words)));
  return units == 0 || (seconds >= RATED_SECONDS && units < seconds * SPARSE_RATE) ||
         _confidence(words) < DOUBTFUL_CONFIDENCE || _looping(words);
}

std::string plain(std::string_view text)
{
  std::string plain;
  for (const char letter : text) {
    const auto byte = static_cast<unsigned char>(letter);
    if (byte >= 0x80U) {
      plain += letter;
    }
    else if (std::isalnum(byte) != 0) {
      plain += static_cast<char>(std::tolower(byte));
    }
  }
  return plain;
}

bool worth_keeping(std::span<const Word> words, const Speech& speech)
{
  if (_looping(words)) {
    return false;
  }
  const auto units = static_cast<double>(vad::content_units(text_of(words)));
  if (speech.uncertain) {
    return units != 0;
  }
  return speech.seconds >= RATED_SECONDS && units >= speech.seconds * SPARSE_RATE;
}

bool improves(std::span<const Word> attempt, const Job& job)
{
  return worth_keeping(attempt, job.speech) &&
         (!worth_keeping(job.words, job.speech) || _confidence(attempt) > _confidence(job.words));
}

void clear_silence(const Job& job, Hypothesis& decoded)
{
  if (decoded.words.empty() || !_silent(job.speech) ||
      !hallucinated(decoded.words, job.speech.seconds))
  {
    return;
  }
  std::clog << "dropped over silence job=" << job.id << " text=" << text_of(decoded.words) << '\n';
  decoded.words.clear();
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
  if (_silent(job.speech)) {
    return {};
  }
  if (hallucinated(decoded.words, job.speech.seconds)) {
    return {
        {job.id, range, "empty_or_sparse"}
    };
  }
  // bad timestamps can't prove speech is missing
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

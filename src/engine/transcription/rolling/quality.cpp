#include "engine/transcription/rolling/quality.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numeric>

namespace engine::transcription::rolling {
namespace {

constexpr auto GUARD = RATE / 2;

bool _content(const Word& word)
{
  return vad::content_units(word.text) != 0;
}

// A timestamp spanning a whole sentence can't localize a single word.
// Coarse groups can still establish that the segment contains speech.
std::vector<Range> _extents(std::span<const Word> words)
{
  std::vector<Range> spans;
  for (std::size_t i = 0; i < words.size();) {
    const auto& word = words[i++];
    if (!_content(word) || word.end <= word.begin) {
      continue;
    }
    std::size_t units = vad::content_units(word.text);
    while (i < words.size() && words[i].begin == word.begin && words[i].end == word.end) {
      units += vad::content_units(words[i++].text);
    }
    if (word.end - word.begin <= (units + 1) * RATE) {
      spans.push_back({word.begin, word.end});
    }
  }
  std::ranges::sort(spans, {}, &Range::begin);
  return spans;
}

std::vector<Range> _gaps(std::span<const Range> spans, Range speech)
{
  std::vector<Range> gaps;
  auto cursor = speech.begin;
  for (const auto& span : spans) {
    if (span.end <= cursor || span.begin >= speech.end) {
      continue;
    }
    if (span.begin > cursor) {
      gaps.push_back({cursor, span.begin});
    }
    cursor = std::max(cursor, span.end);
  }
  if (cursor < speech.end) {
    gaps.push_back({cursor, speech.end});
  }
  return gaps;
}

std::string_view _suspicion(const Job& job, const Hypothesis& decoded)
{
  if (decoded.failure) {
    return "whisper_failed";
  }
  const auto text = text_of(decoded.words);
  if (job.speech.uncertain) {
    return "vad_unavailable";
  }
  if (job.speech.intervals.empty()) {
    return vad::content_units(text) ? "vad_disagreement" : std::string_view{};
  }
  if (vad::content_units(text) == 0) {
    return text.empty() ? "empty" : "punctuation";
  }
  if (looping(decoded.words)) {
    return "repetition";
  }
  if (vad::looks_suspicious(text, job.speech.seconds)) {
    return "sparse";
  }
  return {};
}

} // namespace

std::string word_key(const Word& word)
{
  std::string key;
  for (char ch : word.text) {
    const auto byte = static_cast<unsigned char>(ch);
    if (byte >= 128 || std::isalnum(byte) != 0 || ch == '\'') {
      key += static_cast<char>(std::tolower(byte));
    }
  }
  return key;
}

std::string text_of(std::span<const Word> words)
{
  std::string text;
  for (const auto& word : words) {
    text += word.text;
  }
  return text;
}

std::span<const Word> within(std::span<const Word> words, Range range)
{
  while (!words.empty() && words.front().end <= range.begin) {
    words = words.subspan(1);
  }
  while (!words.empty() && words.back().begin >= range.end) {
    words = words.first(words.size() - 1);
  }
  return words;
}

bool low_confidence(std::span<const Word> words)
{
  const auto poor = std::ranges::count_if(words, [](const Word& word) {
    return !std::isfinite(word.confidence) || word.confidence < 0.25F;
  });
  return poor * 2 > std::ssize(words);
}

bool looping(std::span<const Word> words)
{
  if (words.size() < 10) {
    return false;
  }
  std::vector<std::string> keys;
  for (const auto& word : words) {
    keys.push_back(word_key(word));
  }
  // Short repetitions occur naturally. Look for sustained periodic runs.
  for (std::size_t period = 1; period <= 12 && period < words.size(); ++period) {
    std::size_t run = period;
    for (std::size_t i = period; i < words.size(); ++i) {
      run = keys[i] == keys[i - period] ? run + 1 : period;
      if (run >= std::max<std::size_t>(10, 4 * period)) {
        return true;
      }
    }
  }
  return false;
}

bool covers(std::span<const Word> words, Range target)
{
  const auto spans = _extents(words);
  const auto gaps = _gaps(spans, target);
  return std::ranges::any_of(
             spans,
             [&](Range span) { return span.begin < target.end && span.end > target.begin; }) &&
         std::ranges::none_of(gaps, [](Range gap) { return gap.end - gap.begin >= 2 * RATE; });
}

std::vector<Issue> inspect_text(const Job& job, const Hypothesis& decoded)
{
  const auto reason = _suspicion(job, decoded);
  if (!reason.empty()) {
    Range target{job.begin, job.end};
    if (reason == "empty" || reason == "punctuation") {
      target.begin += job.speech.intervals.front().begin;
      target.end = job.begin + job.speech.intervals.back().end;
    }
    return {
        {job.id, target, reason}
    };
  }
  std::vector<Issue> issues;
  const auto spans = _extents(decoded.words);
  for (const auto& local : job.speech.intervals) {
    const Range speech{local.begin + job.begin, local.end + job.begin};
    for (const auto& gap : _gaps(spans, speech)) {
      const auto length = gap.end - gap.begin;
      const bool whole = length == speech.end - speech.begin;
      if (length >= 2 * RATE || (whole && length >= GUARD)) {
        issues.push_back({job.id, gap, "speech_gap"});
      }
    }
  }
  if (!issues.empty() || decoded.words.empty()) {
    return issues;
  }
  if (low_confidence(decoded.words)) {
    issues.push_back({
        job.id,
        {job.begin, job.end},
        "low_confidence"
    });
  }
  return issues;
}

namespace {

using Keys = std::vector<std::string>;

// One row of word edit distances. Context outside the target never votes.
double _distance(const Keys& a, const Keys& b)
{
  std::vector<std::size_t> row(b.size() + 1);
  std::iota(row.begin(), row.end(), std::size_t{0});
  for (const auto& word : a) {
    auto diagonal = row.front()++;
    for (std::size_t j = 1; j <= b.size(); ++j) {
      const auto previous = row[j];
      row[j] = std::min({row[j - 1] + 1, previous + 1, diagonal + (word != b[j - 1])});
      diagonal = previous;
    }
  }
  return static_cast<double>(row.back()) / static_cast<double>(std::max(a.size(), b.size()));
}

} // namespace

std::optional<std::size_t> consensus(const Issue& issue)
{
  if (issue.candidates.size() < 3) {
    return std::nullopt;
  }
  std::vector<Keys> readings;
  for (const auto& candidate : issue.candidates) {
    auto& keys = readings.emplace_back();
    for (const auto& word : within(candidate, issue.target)) {
      auto key = word_key(word);
      if (!key.empty()) {
        keys.push_back(std::move(key));
      }
    }
    if (keys.empty()) {
      return std::nullopt;
    }
  }
  // Choose an actual reading with two close neighbours, ignoring outliers.
  std::optional<std::size_t> best;
  double cost = 1.0;
  for (std::size_t i = 0; i < readings.size(); ++i) {
    std::vector<double> distances;
    for (std::size_t j = 0; j < readings.size(); ++j) {
      if (i != j) {
        distances.push_back(_distance(readings[i], readings[j]));
      }
    }
    std::ranges::sort(distances);
    const auto score = distances[0] + distances[1];
    if (distances[1] <= 1.0 / 3 && score < cost) {
      best = i;
      cost = score;
    }
  }
  return best;
}

} // namespace engine::transcription::rolling

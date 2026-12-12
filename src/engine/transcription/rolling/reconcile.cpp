#include "engine/transcription/rolling/reconcile.hpp"

#include <algorithm>
#include <cctype>
#include <iterator>
#include <map>
#include <numeric>
#include <utility>

namespace engine::transcription::rolling {

namespace {

struct AlignmentWord
{
  const Word* word;
  std::string_view normalized;
};

constexpr std::uint64_t TOLERANCE = RATE * 3 / 4;

std::uint64_t _distance(std::uint64_t left, std::uint64_t right)
{
  return left > right ? left - right : right - left;
}

std::string _normalize(std::string_view text)
{
  const auto letter = [](char ch) {
    const auto byte = static_cast<unsigned char>(ch);
    return std::isalnum(byte) != 0 || byte >= 0x80U;
  };
  while (!text.empty() && !letter(text.front())) {
    text.remove_prefix(1);
  }
  while (!text.empty() && !letter(text.back())) {
    text.remove_suffix(1);
  }
  std::string normalized(text);
  std::ranges::transform(normalized, normalized.begin(), [](char ch) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  });
  return normalized;
}

std::vector<std::string> _normalize_words(std::span<const Word> words)
{
  std::vector<std::string> normalized;
  normalized.reserve(words.size());
  std::ranges::transform(words, std::back_inserter(normalized), _normalize, &Word::text);
  return normalized;
}

std::int64_t _weight(const AlignmentWord& left, const AlignmentWord& right, std::uint64_t tolerance,
                     std::int64_t shift)
{
  const auto& old = *left.word;
  const auto& next = *right.word;
  const auto extent_guard = shift == 0 ? tolerance : 2 * TOLERANCE;
  if (old.begin > next.end + extent_guard || next.begin > old.end + extent_guard) {
    return 0;
  }
  const auto left_mid = static_cast<std::int64_t>(std::midpoint(old.begin, old.end));
  const auto right_mid = static_cast<std::int64_t>(std::midpoint(next.begin, next.end));
  const auto distance = old.timed && next.timed
                            ? static_cast<std::uint64_t>(std::abs(left_mid - right_mid - shift))
                            : 0;
  if (distance > tolerance) {
    return 0;
  }
  if (old.text != next.text && (left.normalized.empty() || left.normalized != right.normalized)) {
    return 0;
  }
  return static_cast<std::int64_t>(1'000'000 - distance);
}

using Match = std::pair<std::size_t, std::size_t>;

// match acoustic occurrences in order, since a gap can represent an insertion,
// omission, or substitution, a matching anchor does not authorize deleting it.
std::vector<Match> _align(std::span<const Word> old, std::span<const Word> next)
{
  if (old.empty() || next.empty()) {
    return {};
  }
  const auto left = _normalize_words(old);
  const auto right = _normalize_words(next);
  std::map<std::string_view, std::size_t> left_counts;
  std::map<std::string_view, std::size_t> right_counts;
  for (const auto& word : left) {
    ++left_counts[word];
  }
  for (const auto& word : right) {
    ++right_counts[word];
  }
  std::vector<bool> unique_left(left.size());
  std::vector<bool> unique_right(right.size());
  std::ranges::transform(left, unique_left.begin(), [&left_counts](const auto& word) {
    return left_counts.at(word) == 1 && !word.empty();
  });
  std::ranges::transform(right, unique_right.begin(), [&right_counts](const auto& word) {
    return right_counts.at(word) == 1 && !word.empty();
  });
  // Estimate a shared timestamp drift from matching, duration-consistent
  // anchors. A single match cannot establish an offset, especially when the
  // speaker repeats a word. Keep the original timestamps for output.
  constexpr auto bin = static_cast<std::int64_t>(RATE / 20);
  std::map<std::int64_t, unsigned> offsets;
  for (std::size_t i = 0; i < old.size(); ++i) {
    for (std::size_t j = 0; j < next.size(); ++j) {
      if (left[i].empty() || left[i] != right[j] || !old[i].timed || !next[j].timed ||
          _distance(old[i].end - old[i].begin, next[j].end - next[j].begin) > RATE / 5)
      {
        continue;
      }
      const auto delta = static_cast<std::int64_t>(std::midpoint(old[i].begin, old[i].end)) -
                         static_cast<std::int64_t>(std::midpoint(next[j].begin, next[j].end));
      if (std::abs(delta) <= static_cast<std::int64_t>(2 * TOLERANCE)) {
        const auto bucket = (delta + (delta >= 0 ? bin / 2 : -bin / 2)) / bin;
        ++offsets[bucket];
      }
    }
  }
  std::int64_t shift = 0;
  unsigned support = 1;
  bool tied = false;
  for (const auto& [bucket, count] : offsets) {
    if (count > support) {
      shift = bucket * bin;
      support = count;
      tied = false;
    }
    else if (count == support) {
      tied = true;
    }
  }
  if (tied || support < 2 || left_counts.size() < 2 || right_counts.size() < 2) {
    shift = 0;
  }
  const auto weight_at = [&](std::size_t i, std::size_t j) {
    // A unique lexical anchor can tolerate more timestamp drift. Repeated
    // words use the narrow guard so adjacent occurrences remain distinct.
    const auto tolerance = unique_left[i] && unique_right[j] ? 2 * TOLERANCE : TOLERANCE;
    return _weight({.word = &old[i], .normalized = left[i]},
                   {.word = &next[j], .normalized = right[j]}, tolerance, shift);
  };
  const auto stride = next.size() + 1;
  std::vector<std::int64_t> scores((old.size() + 1) * stride);
  const auto score = [&](std::size_t i, std::size_t j) -> std::int64_t& {
    return scores[(i * stride) + j];
  };
  for (std::size_t i = old.size(); i-- > 0;) {
    for (std::size_t j = next.size(); j-- > 0;) {
      score(i, j) = std::max(score(i + 1, j), score(i, j + 1));
      if (const auto weight = weight_at(i, j); weight != 0) {
        score(i, j) = std::max(score(i, j), weight + score(i + 1, j + 1));
      }
    }
  }
  std::vector<Match> matches;
  for (std::size_t i = 0, j = 0; i < old.size() && j < next.size();) {
    if (const auto weight = weight_at(i, j); weight != 0) {
      if (score(i, j) == weight + score(i + 1, j + 1)) {
        matches.emplace_back(i++, j++);
        continue;
      }
    }
    if (score(i + 1, j) >= score(i, j + 1)) {
      ++i;
    }
    else {
      ++j;
    }
  }
  return matches;
}

void _append(std::vector<Word>& out, std::span<const Word> words)
{
  out.insert(out.end(), words.begin(), words.end());
}

void _gap(Reconciliation& result, std::span<const Word> old, std::span<const Word> next,
          std::uint64_t middle, std::uint64_t previous_end, std::span<const Word> replay)
{
  while (!old.empty() && !next.empty()) {
    // preserve unmatched words whose acoustic intervals are distinct.
    if (old.front().end <= next.front().begin) {
      result.words.push_back(old.front());
      old = old.subspan(1);
      continue;
    }
    if (next.front().end <= old.front().begin) {
      result.words.push_back(next.front());
      next = next.subspan(1);
      continue;
    }

    // competing hypotheses for the same interval, possibly different word
    // counts. Keep one complete hypothesis rather than splicing its words.
    result.ambiguous = true;
    const auto begin = std::min(old.front().begin, next.front().begin);
    auto end = std::max(old.front().end, next.front().end);
    std::size_t i = 1;
    std::size_t j = 1;
    while ((i < old.size() && old[i].begin < end) || (j < next.size() && next[j].begin < end)) {
      if (i < old.size() && old[i].begin < end) {
        end = std::max(end, old[i++].end);
      }
      if (j < next.size() && next[j].begin < end) {
        end = std::max(end, next[j++].end);
      }
    }

    const auto left = old.first(i);
    const auto right = next.first(j);
    const auto left_matches = _align(left, replay).size();
    const auto right_matches = _align(right, replay).size();
    // compare the fraction supported by a boundary re-decode. Without
    // agreement prefer the hypothesis with greater acoustic margin.
    const auto left_support = left_matches * right.size();
    const auto right_support = right_matches * left.size();
    result.unresolved = result.unresolved || left_support == right_support;
    const bool use_left = left_support == right_support ? std::midpoint(begin, end) < middle
                                                        : left_support > right_support;
    // The older decode cannot refute words whose extent reaches audio it
    // never saw. Coarse segment timestamps can otherwise make the entire
    // newer tail look like a single conflicting overlap.
    const bool crosses_end = std::ranges::any_of(
        right, [previous_end](const Word& word) { return word.end > previous_end; });
    if (crosses_end && left_support >= right_support) {
      result.unverified_extent = true;
      result.unresolved = true;
    }
    _append(result.words, use_left && !crosses_end ? left : right);
    old = old.subspan(i);
    next = next.subspan(j);
  }
  _append(result.words, old);
  _append(result.words, next);
}

} // namespace

Reconciliation reconcile(std::span<const Word> previous, std::span<const Word> current,
                         std::uint64_t middle, std::uint64_t previous_end,
                         std::span<const Word> replay)
{
  Reconciliation result;
  result.words.reserve(previous.size() + current.size());
  const auto matches = _align(previous, current);
  std::size_t i = 0;
  std::size_t j = 0;
  for (const auto& [left, right] : matches) {
    _gap(result, previous.subspan(i, left - i), current.subspan(j, right - j), middle, previous_end,
         replay);
    const auto& a = previous[left];
    const auto& b = current[right];
    result.words.push_back(!b.timed || (a.timed && std::midpoint(a.begin, a.end) < middle) ? a : b);
    i = left + 1;
    j = right + 1;
  }
  _gap(result, previous.subspan(i), current.subspan(j), middle, previous_end, replay);
  return result;
}

bool has_new_words(std::span<const Word> previous, std::span<const Word> current,
                   std::uint64_t previous_end)
{
  const auto matches = _align(previous, current);
  std::size_t cursor = 0;
  for (std::size_t j = 0; j < current.size(); ++j) {
    if (cursor < matches.size() && matches[cursor].second == j) {
      ++cursor;
      continue;
    }
    const auto& word = current[j];
    if (vad::content_units(word.text) == 0 || word.end <= previous_end) {
      continue;
    }
    if (!word.timed || word.begin >= previous_end || word.end - previous_end >= TOLERANCE) {
      return true;
    }
  }
  return false;
}

} // namespace engine::transcription::rolling

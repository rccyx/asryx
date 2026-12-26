#include "engine/transcription/rolling/reconcile.hpp"

#include "engine/transcription/rolling/quality.hpp"

#include <algorithm>
#include <cstdlib>
#include <utility>
#include <vector>

namespace engine::transcription::rolling {
namespace {
using View = std::span<const Word>;

bool _same_text(const Word& left, const Word& right)
{
  return left.text == right.text;
}

bool _same_occurrence(const Word& left, const Word& right)
{
  return left.timed && right.timed && left.begin < right.end && right.begin < left.end &&
         left.end - left.begin <= 2 * RATE && right.end - right.begin <= 2 * RATE &&
         _same_text(left, right);
}

bool _unique(View words, View phrase)
{
  std::size_t matches = 0;
  for (std::size_t i = 0; i + phrase.size() <= words.size(); ++i) {
    if (std::ranges::equal(words.subspan(i, phrase.size()), phrase, _same_text) && ++matches > 1) {
      return false;
    }
  }
  return matches == 1;
}

bool _shared(const Word& word, Range overlap)
{
  return word.timed && word.begin >= overlap.begin && word.end <= overlap.end &&
         word.begin < word.end;
}

bool _duplicate(View left, View right, Range overlap, std::size_t n)
{
  const auto suffix = left.last(n);
  const auto prefix = right.first(n);
  const auto shared = [overlap](const Word& word) {
    return _shared(word, overlap);
  };
  return std::ranges::all_of(suffix, shared) && std::ranges::all_of(prefix, shared) &&
         std::ranges::equal(suffix, prefix, _same_occurrence) &&
         std::ranges::any_of(prefix,
                             [&](const Word& word) { return word.text != prefix[0].text; }) &&
         _unique(left, suffix) && _unique(right, prefix);
}

constexpr std::int64_t DRIFT = 3 * RATE;
constexpr std::size_t ENOUGH = 3;

using Match = std::pair<std::size_t, std::size_t>;

bool _same_speech(const Word& left, const Word& right)
{
  const auto apart = static_cast<std::int64_t>(left.begin) - static_cast<std::int64_t>(right.begin);
  if (left.timed && right.timed && std::abs(apart) > DRIFT) {
    return false;
  }
  const auto text = plain(left.text);
  return !text.empty() && text == plain(right.text);
}

std::vector<std::size_t> _shared_lengths(View left, View right)
{
  const auto width = right.size() + 1;
  std::vector<std::size_t> best((left.size() + 1) * width);
  for (auto i = left.size(); i-- > 0;) {
    for (auto j = right.size(); j-- > 0;) {
      best[(i * width) + j] =
          _same_speech(left[i], right[j])
              ? 1 + best[((i + 1) * width) + j + 1]
              : std::max(best[((i + 1) * width) + j], best[(i * width) + j + 1]);
    }
  }
  return best;
}

std::vector<Match> _align(View left, View right)
{
  const auto width = right.size() + 1;
  const auto best = _shared_lengths(left, right);
  std::vector<Match> matches;
  for (std::size_t i = 0, j = 0; i < left.size() && j < right.size();) {
    if (_same_speech(left[i], right[j])) {
      matches.emplace_back(i++, j++);
    }
    else if (best[((i + 1) * width) + j] >= best[(i * width) + j + 1]) {
      ++i;
    }
    else {
      ++j;
    }
  }
  return matches;
}

Join _splice(View left, View right)
{
  const auto matches = _align(left, right);
  if (matches.size() < ENOUGH || matches.size() * 2 < std::min(left.size(), right.size())) {
    return {};
  }
  const auto [left_first, right_first] = matches.front();
  const auto [left_last, right_last] = matches.back();
  if (right_last - right_first > left_last - left_first) {
    return {.skip_right = right_first, .drop_left = left.size() - left_first};
  }
  return {.skip_right = right_last + 1};
}
} // namespace

Join reconcile(Boundary boundary)
{
  const View left = boundary.left.words;
  const View right = boundary.right.words;
  const Range overlap{boundary.right.begin, boundary.left.end};
  for (auto n = std::min(left.size(), right.size()); n >= 2; --n) {
    if (_duplicate(left, right, overlap, n)) {
      return {.skip_right = n};
    }
  }
  const auto from =
      std::ranges::find_if(left, [overlap](const Word& word) { return word.end > overlap.begin; });
  const auto to = std::ranges::find_if(
      right, [overlap](const Word& word) { return word.begin >= overlap.end; });
  return _splice({from, left.end()}, {right.begin(), to});
}

void insert_passage(Job& job, std::span<const Word> passage)
{
  std::size_t cursor = 0;
  for (const auto& word : passage) {
    auto at = job.words.begin() + static_cast<std::ptrdiff_t>(cursor);
    while (at != job.words.end() && at->end <= word.begin) {
      ++at;
    }
    if (at != job.words.end() && _same_occurrence(*at, word)) {
      cursor = static_cast<std::size_t>(at - job.words.begin()) + 1;
      continue;
    }
    while (at != job.words.end() && at->begin <= word.begin) {
      ++at;
    }
    cursor = static_cast<std::size_t>(at - job.words.begin()) + 1;
    job.words.insert(at, word);
  }
}

} // namespace engine::transcription::rolling

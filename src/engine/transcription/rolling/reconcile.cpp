#include "engine/transcription/rolling/reconcile.hpp"

#include <algorithm>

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
  return {};
}

// Recovery only adds text. Match occurrences one-to-one, never by vocabulary alone.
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

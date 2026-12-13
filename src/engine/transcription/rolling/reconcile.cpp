#include "engine/transcription/rolling/reconcile.hpp"

#include "engine/transcription/rolling/quality.hpp"

#include <algorithm>

namespace engine::transcription::rolling {
namespace {

using View = std::span<const Word>;

struct Anchor
{
  std::size_t original;
  std::size_t replay;
};

bool _same(const Word& a, const Word& b)
{
  constexpr auto DRIFT = RATE * 2;
  if (a.end + DRIFT < b.begin || b.end + DRIFT < a.begin) {
    return false;
  }
  const auto key = word_key(a);
  return !key.empty() && key == word_key(b);
}

// Count every occurrence, including overlapping repeats.
bool _unique(View words, View phrase)
{
  bool found = false;
  for (std::size_t i = 0; i + phrase.size() <= words.size(); ++i) {
    if (std::ranges::equal(words.subspan(i, phrase.size()), phrase,
                           [](const Word& a, const Word& b) { return word_key(a) == word_key(b); }))
    {
      if (found) {
        return false;
      }
      found = true;
    }
  }
  return found;
}

bool _distinct(View phrase)
{
  return phrase.size() >= 2 && std::ranges::any_of(phrase, [&](const Word& word) {
           return word_key(word) != word_key(phrase.front());
         });
}

std::optional<Anchor> _anchor(View original, View replay)
{
  // Search for a distinctive phrase, in the order supplied by the decoder.
  for (std::size_t i = 0; i + 1 < original.size(); ++i) {
    for (std::size_t j = 0; j + 1 < replay.size(); ++j) {
      const auto a = original.subspan(i, 2);
      const auto b = replay.subspan(j, 2);
      if (std::ranges::equal(a, b, _same) && _distinct(a) && _unique(original, a) &&
          _unique(replay, b))
      {
        return Anchor{.original = i, .replay = j};
      }
    }
  }
  return std::nullopt;
}

bool _preserves(View original, View replay)
{
  for (const auto& word : original) {
    if (word_key(word).empty()) {
      continue;
    }
    const auto found =
        std::ranges::find_if(replay, [&](const Word& next) { return _same(word, next); });
    if (found == replay.end()) {
      return false;
    }
    replay = replay.subspan(static_cast<std::size_t>(found - replay.begin()) + 1);
  }
  return true;
}

// Detect a deletion between matching words, including a lost repetition.
// A different reading at the same position is fine.
bool _omits(View source, View passage)
{
  if (source.size() > passage.size()) {
    return true;
  }
  for (std::size_t i = 0; i + 2 < source.size(); ++i) {
    const auto pair = source.subspan(i, 2);
    if (!_unique(source, pair)) {
      continue;
    }
    const auto at = std::ranges::search(passage, pair, _same);
    if (at.empty() || !_unique(passage, pair)) {
      continue;
    }
    const auto rest = passage.subspan(static_cast<std::size_t>(at.end() - passage.begin()));
    const auto old = source.subspan(i + 2);
    if (rest.size() >= 2 && !_same(old.front(), rest.front()) && _anchor(old, rest.first(2))) {
      return true;
    }
  }
  return false;
}

Join _bridge(Boundary boundary, View replay)
{
  const View left = boundary.left.words;
  const View right = boundary.right.words;
  const auto start = _anchor(left, replay);
  if (!start) {
    return {.disputed = true};
  }
  const auto tail = replay.subspan(start->replay);
  std::optional<Anchor> finish;
  for (std::size_t n = right.size(); n >= 2; --n) {
    const auto phrase = right.subspan(n - 2, 2);
    if (auto match = _anchor(phrase, tail); match && _unique(right, phrase)) {
      finish = Anchor{.original = n - 2, .replay = match->replay};
      break;
    }
  }
  if (!finish) {
    return {.disputed = true};
  }
  const auto passage = tail.first(finish->replay + 2);
  const auto replaced = left.subspan(start->original);
  const auto skipped = right.first(finish->original + 2);
  if (_omits(replaced, passage) || _omits(skipped, passage)) {
    return {.disputed = true};
  }
  return {.trim_left = replaced.size(),
          .skip_right = skipped.size(),
          .bridge = Words(passage.begin(), passage.end())};
}

} // namespace

bool repeats_tail(Boundary boundary)
{
  const View left = boundary.left.words;
  auto right = View(boundary.right.words);
  while (!right.empty() && vad::content_units(right.back().text) == 0) {
    right = right.first(right.size() - 1);
  }
  return !right.empty() && right.size() <= left.size() &&
         std::ranges::equal(left.last(right.size()), right, _same);
}

Join reconcile(Boundary boundary, View replay)
{
  const View left = boundary.left.words;
  const View right = boundary.right.words;
  if (left.empty() || right.empty()) {
    return {};
  }
  if (left.back().end <= right.front().begin && !_same(left.back(), right.front())) {
    // Keep both occurrences when the complete phrases are disjoint.
    return {};
  }
  if (!replay.empty()) {
    return _bridge(boundary, replay);
  }
  const Range overlap{boundary.right.begin, boundary.left.end};
  const auto limit = std::min(left.size(), right.size());
  for (auto n = limit; n >= 2; --n) {
    const auto phrase = right.first(n);
    if (left[left.size() - n].end + RATE < overlap.begin ||
        phrase.back().begin > overlap.end + RATE)
    {
      continue;
    }
    // Two whole phrases at disjoint times may be deliberate repetitions.
    if (left.back().end <= phrase.front().begin || phrase.back().end <= left[left.size() - n].begin)
    {
      continue;
    }
    const auto suffix = left.last(n);
    if (!_distinct(phrase) || !_unique(left, suffix) || !_unique(right, phrase)) {
      continue;
    }
    if (std::ranges::equal(suffix, phrase, _same)) {
      return {.skip_right = n};
    }
    // One different word between otherwise matching cuts needs no replay.
    const auto mismatch = std::ranges::mismatch(suffix, phrase, _same);
    const auto index = static_cast<std::size_t>(mismatch.in1 - suffix.begin());
    if (n >= 4 && suffix[index].begin <= phrase[index].end + (RATE / 2) &&
        phrase[index].begin <= suffix[index].end + (RATE / 2) &&
        std::ranges::equal(suffix.subspan(index + 1), phrase.subspan(index + 1), _same))
    {
      const auto repeated = [index](View words) {
        return (index && _same(words[index], words[index - 1])) ||
               (index + 1 < words.size() && _same(words[index], words[index + 1]));
      };
      if (repeated(phrase) || repeated(suffix)) {
        return {.disputed = true};
      }
      return index < n / 2 ? Join{.skip_right = n} : Join{.trim_left = n};
    }
  }
  return {.disputed = true};
}

bool insert_passage(Job& job, View passage)
{
  if (passage.empty()) {
    return false;
  }
  const View current = job.words;
  if (current.empty()) {
    job.words.assign(passage.begin(), passage.end());
    return true;
  }
  const auto start = _anchor(current, passage);
  if (!start) {
    for (std::size_t i = 1; i < current.size(); ++i) {
      if (current[i - 1].end <= passage.front().begin && passage.back().end <= current[i].begin) {
        job.words.insert(job.words.begin() + static_cast<std::ptrdiff_t>(i), passage.begin(),
                         passage.end());
        return true;
      }
    }
    if (current.back().end <= passage.front().begin) {
      job.words.insert(job.words.end(), passage.begin(), passage.end());
      return true;
    }
    if (passage.back().end <= current.front().begin) {
      job.words.insert(job.words.begin(), passage.begin(), passage.end());
      return true;
    }
    return false;
  }
  const auto suffix = current.subspan(start->original);
  const auto next = passage.subspan(start->replay);
  auto last = *start;
  for (std::size_t i = 1; i + 1 < suffix.size(); ++i) {
    const auto match = _anchor(suffix.subspan(i, 2), next);
    if (match && start->replay + match->replay > last.replay) {
      last = {.original = start->original + i, .replay = start->replay + match->replay};
    }
  }
  const auto begin = start->original == 0 ? 0 : start->replay;
  const auto end = last.original + 2 == current.size() ? passage.size() : last.replay + 2;
  const auto replacement = passage.subspan(begin, end - begin);
  if (!_preserves(current.subspan(start->original, last.original + 2 - start->original),
                  replacement))
  {
    return false;
  }
  Words updated(current.begin(), current.begin() + static_cast<std::ptrdiff_t>(start->original));
  updated.insert(updated.end(), replacement.begin(), replacement.end());
  updated.insert(updated.end(), current.begin() + static_cast<std::ptrdiff_t>(last.original + 2),
                 current.end());
  job.words = std::move(updated);
  return true;
}

} // namespace engine::transcription::rolling

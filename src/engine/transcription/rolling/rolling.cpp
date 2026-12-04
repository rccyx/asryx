#include "engine/transcription/rolling/rolling.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <utility>

namespace engine::transcription::rolling {

namespace {

constexpr std::uint64_t CHECK_STEP = 2 * RATE;
constexpr std::uint64_t PROBE = 3 * RATE;
constexpr std::uint64_t SILENCE = RATE * 3 / 4;
constexpr std::uint64_t TIMESTAMP_TOLERANCE = RATE * 3 / 4;
constexpr std::size_t MAX_CONTEXT_CHARS = 220;

std::uint64_t _midpoint(const Word& word)
{
  return word.begin + ((word.end - word.begin) / 2);
}

std::uint64_t _distance(std::uint64_t a, std::uint64_t b)
{
  return a > b ? a - b : b - a;
}

std::string _normalize(std::string_view text)
{
  std::string result;
  for (char ch : text) {
    const auto byte = static_cast<unsigned char>(ch);
    if (std::isalnum(byte) != 0 || byte >= 0x80U) {
      result.push_back(static_cast<char>(std::tolower(byte)));
    }
  }
  return result;
}

bool _matches(const Word& old, const Word& next)
{
  const auto normalized = _normalize(old.text);
  return !normalized.empty() && normalized == _normalize(next.text) &&
         _distance(_midpoint(old), _midpoint(next)) <= TIMESTAMP_TOLERANCE;
}

struct Seam
{
  std::size_t previous;
  std::size_t current;
};

// Prefer a matching run near the middle of the shared audio. Time proximity
// distinguishes a repeated spoken word from a duplicate decode of that word.
Seam _seam(const std::vector<Word>& previous, const std::vector<Word>& current,
           std::uint64_t middle, std::uint64_t overlap_end)
{
  if (current.empty() || current.front().begin >= overlap_end) {
    return {.previous = previous.size(), .current = 0};
  }

  Seam seam{
      .previous = static_cast<std::size_t>(std::ranges::count_if(
          previous, [middle](const Word& word) { return _midpoint(word) < middle; })),
      .current = static_cast<std::size_t>(std::ranges::count_if(
          current, [middle](const Word& word) { return _midpoint(word) < middle; })),
  };
  std::size_t best_run = 0;
  std::uint64_t best_distance = 2 * OVERLAP;

  for (std::size_t i = 0; i < previous.size(); ++i) {
    for (std::size_t j = 0; j < current.size() && current[j].begin < overlap_end; ++j) {
      std::size_t run = 0;
      while (i + run < previous.size() && j + run < current.size() &&
             current[j + run].begin < overlap_end && _matches(previous[i + run], current[j + run]))
      {
        ++run;
      }
      for (std::size_t k = 0; k < run; ++k) {
        const auto distance = _distance(_midpoint(previous[i + k]), middle) +
                              _distance(_midpoint(previous[i + k]), _midpoint(current[j + k]));
        if (run > best_run || (run == best_run && distance < best_distance)) {
          seam = {.previous = i + k + 1, .current = j + k + 1};
          best_run = run;
          best_distance = distance;
        }
      }
    }
  }
  return seam;
}

} // namespace

Processor::Processor(Decode decode, Inspect inspect, std::string base_prompt)
    : _decode(std::move(decode))
    , _inspect(std::move(inspect))
    , _base_prompt(std::move(base_prompt))
{
  _audio.reserve(LIMIT);
}

std::string Processor::_build_prompt() const
{
  std::string_view tail(_committed);
  if (tail.size() > MAX_CONTEXT_CHARS) {
    tail.remove_prefix(tail.size() - MAX_CONTEXT_CHARS);
    while (!tail.empty() && (static_cast<unsigned char>(tail.front()) & 0xc0U) == 0x80U) {
      tail.remove_prefix(1);
    }
    const auto space = tail.find(' ');
    if (space != std::string_view::npos) {
      tail.remove_prefix(space + 1);
    }
  }
  std::string prompt = _base_prompt;
  if (!prompt.empty() && !tail.empty() && prompt.back() != ' ' && tail.front() != ' ') {
    prompt.push_back(' ');
  }
  prompt.append(tail);
  return prompt;
}

void Processor::_merge(std::vector<Word> words, bool final)
{
  const auto window_end = _base + _audio.size();
  const auto next_base = final ? window_end : window_end - OVERLAP;
  std::size_t skip = 0;

  if (_sealed && !_pending.empty()) {
    const auto seam = _seam(_pending, words, _base + (OVERLAP / 2), _base + OVERLAP);
    for (std::size_t i = 0; i < seam.previous; ++i) {
      _committed += _pending[i].text;
    }
    skip = seam.current;
  }
  else if (_sealed) {
    // The previous window was silent in the overlap. Keep newly recognized speech.
    skip = 0;
  }

  _pending.clear();
  for (std::size_t i = skip; i < words.size(); ++i) {
    auto& word = words[i];
    if (final || word.end <= next_base) {
      _committed += word.text;
    }
    else {
      _pending.push_back(std::move(word));
    }
  }
}

yx::Result<void> Processor::_seal(Speech speech, bool final)
{
  std::vector<Word> words;
  if (speech.end != 0) {
    auto decoded = _decode(_audio, _build_prompt(), speech);
    if (!decoded) {
      return std::unexpected(decoded.error());
    }
    const auto limit = static_cast<std::uint64_t>(_audio.size());
    std::uint64_t prior_end = 0;
    for (auto& word : *decoded) {
      word.end = std::clamp(word.end, prior_end, limit);
      word.begin = std::clamp(word.begin, prior_end, word.end);
      prior_end = word.end;
      word.begin += _base;
      word.end += _base;
    }
    std::erase_if(*decoded, [](const Word& word) { return word.text.empty(); });
    words = std::move(*decoded);
  }

  _merge(std::move(words), final);
  if (final) {
    _audio.clear();
    return yx::ok();
  }

  const auto advance = _audio.size() - OVERLAP;
  _audio.erase(_audio.begin(), _audio.begin() + static_cast<std::ptrdiff_t>(advance));
  _base += advance;
  _sealed = true;
  _next_check = TARGET;
  return yx::ok();
}

yx::Result<void> Processor::append(std::span<const float> samples)
{
  while (!samples.empty()) {
    const auto count = std::min(samples.size(), _next_check - _audio.size());
    _audio.insert(_audio.end(), samples.begin(),
                  samples.begin() + static_cast<std::ptrdiff_t>(count));
    samples = samples.subspan(count);
    if (_audio.size() != _next_check) {
      continue;
    }

    // Probe only the recent tail until a seal is likely. Full-window VAD runs
    // once at a hard cut, or to verify a proposed silence boundary.
    bool should_seal = _audio.size() == LIMIT;
    if (!should_seal) {
      const auto tail = std::span<const float>(_audio).last(PROBE);
      const auto speech = _inspect(tail);
      if (!speech) {
        return std::unexpected(speech.error());
      }
      should_seal = tail.size() - std::min<std::uint64_t>(speech->end, tail.size()) >= SILENCE;
    }
    if (should_seal) {
      const auto speech = _inspect(_audio);
      if (!speech) {
        return std::unexpected(speech.error());
      }
      const auto end = std::min<std::uint64_t>(speech->end, _audio.size());
      should_seal = _audio.size() == LIMIT || _audio.size() - end >= SILENCE;
      if (should_seal) {
        const auto sealed = _seal(*speech, false);
        if (!sealed) {
          return sealed;
        }
      }
    }
    if (!should_seal) {
      _next_check = std::min(LIMIT, _next_check + CHECK_STEP);
    }
  }
  return yx::ok();
}

yx::Result<std::string> Processor::finish()
{
  // The retained overlap alone is already decoded. Do not infer it again.
  if (_sealed && _audio.size() == OVERLAP) {
    for (const auto& word : _pending) {
      _committed += word.text;
    }
  }
  else if (!_audio.empty()) {
    const auto speech = _inspect(_audio);
    if (!speech) {
      return std::unexpected(speech.error());
    }
    const auto done = _seal(*speech, true);
    if (!done) {
      return std::unexpected(done.error());
    }
  }
  return yx::ok(std::move(_committed));
}

} // namespace engine::transcription::rolling

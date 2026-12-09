#include "engine/transcription/rolling/rolling.hpp"

#include "engine/transcription/rolling/reconcile.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <iterator>
#include <numeric>
#include <utility>

namespace engine::transcription::rolling {

namespace {

constexpr std::uint64_t CHECK_STEP = 2 * RATE;
constexpr std::uint64_t PROBE = 3 * RATE;
constexpr std::uint64_t SILENCE = RATE * 3 / 4;
constexpr std::uint64_t GUARD = RATE * 3 / 4;
constexpr std::uint64_t REPLAY_MARGIN = 2 * RATE;
constexpr std::size_t MAX_CONTEXT_TOKENS = 224;
constexpr std::size_t MAX_HISTORY_BYTES = 220;

} // namespace

Processor::Processor(Decode decode, Inspect inspect, std::vector<std::int32_t> base_prompt,
                     Standalone standalone)
    : _decode(std::move(decode))
    , _inspect(std::move(inspect))
    , _standalone(std::move(standalone))
    , _base_prompt(std::move(base_prompt))
{
  _audio.reserve(LIMIT);
}

std::vector<std::int32_t> Processor::_build_prompt() const
{
  auto prompt = _base_prompt;
  for (const auto& word : _history) {
    prompt.insert(prompt.end(), word.tokens.begin(), word.tokens.end());
  }
  return prompt;
}

void Processor::_commit(const Word& word)
{
  _committed += word.text;
  // Preserve the short textual history of the original rolling path,
  // while carrying its native token IDs rather than retokenizing.
  _history.push_back({word.text.size(), word.tokens});
  _history_bytes += word.text.size();
  _history_tokens += word.tokens.size();
  const auto budget = MAX_CONTEXT_TOKENS - std::min(MAX_CONTEXT_TOKENS, _base_prompt.size());
  while (_history_bytes > MAX_HISTORY_BYTES || _history_tokens > budget) {
    _history_bytes -= _history.front().bytes;
    _history_tokens -= _history.front().tokens.size();
    _history.pop_front();
  }
}

std::string Processor::take_committed()
{
  return std::exchange(_committed, {});
}

yx::Result<std::vector<Word>> Processor::_decode_words(std::span<const float> audio,
                                                       std::uint64_t base, Speech speech,
                                                       DecodePurpose purpose)
{
  const auto prompt = purpose == DecodePurpose::primary ? _build_prompt() : _base_prompt;
  auto decoded = _decode(audio, prompt, speech, purpose);
  if (!decoded) {
    return std::unexpected(decoded.error());
  }
  for (auto& word : *decoded) {
    const auto limit = static_cast<std::uint64_t>(audio.size());
    word.end = std::min(word.end, limit);
    word.begin = std::min(word.begin, word.end);
    word.begin += base;
    word.end += base;
  }
  std::erase_if(*decoded, [](const Word& word) { return word.text.empty(); });
  return decoded;
}

yx::Result<void> Processor::_merge(std::vector<Word> words, std::uint64_t next_base, bool final)
{
  if (_sealed && !_pending.empty()) {
    // Only the previous shared region and its timestamp guard participate.
    const auto split = std::find_if(words.begin(), words.end(), [&](const Word& word) {
      return word.begin >= _previous_end + GUARD;
    });
    const auto count = static_cast<std::size_t>(split - words.begin());
    const auto prefix = std::span<const Word>(words).first(count);
    const auto middle = std::midpoint(_base, _previous_end);
    auto merged = reconcile(_pending, prefix, middle, _previous_end);
    if (merged.ambiguous) {
      // One localized re-decode of the disputed seam, with real audio on
      // both sides. Do not reprocess a completed window or the whole session.
      std::vector<float> boundary = _left_context;
      const auto right =
          std::min<std::uint64_t>(_audio.size(), _previous_end - _base + REPLAY_MARGIN);
      boundary.insert(boundary.end(), _audio.begin(),
                      _audio.begin() + static_cast<std::ptrdiff_t>(right));
      YX_TRY(speech, _inspect(boundary));
      if (speech.end != 0) {
        YX_TRY(replay,
               _decode_words(boundary, _base - _left_context.size(), speech, DecodePurpose::seam));
        merged = reconcile(_pending, prefix, middle, _previous_end, replay);
      }
      _ambiguous = _ambiguous || merged.unresolved;
      _unverified_extent = _unverified_extent || merged.unverified_extent;
    }
    merged.words.insert(merged.words.end(), std::make_move_iterator(split),
                        std::make_move_iterator(words.end()));
    words = std::move(merged.words);
  }

  _pending.clear();
  const auto cutoff = next_base > GUARD ? next_base - GUARD : 0;
  // Once an uncertain word is encountered, retain the whole ordered tail.
  bool pending = false;
  for (auto& word : words) {
    pending = pending || (!final && word.end > cutoff);
    if (pending) {
      _pending.push_back(std::move(word));
    }
    else {
      _commit(word);
    }
  }
  return yx::ok();
}

yx::Result<std::vector<Word>> Processor::_recover_tail(std::vector<Word> words, Speech speech)
{
  if (!_sealed || words.empty() || speech.end <= _retained ||
      has_new_words(_pending, words, _previous_end))
  {
    return yx::ok(std::move(words));
  }

  // The whole window contains speech but the output appears to cover only
  // previously decoded audio. Recheck the unseen PCM independently of the
  // overlap. VAD padding at the seam is not evidence of missing speech.
  YX_TRY(unseen, _inspect(std::span<const float>(_audio).subspan(_retained)));
  if (unseen.end == 0) {
    return yx::ok(std::move(words));
  }
  YX_TRY(retry, _decode_words(_audio, _base, speech, DecodePurpose::tail_retry));
  if (has_new_words(_pending, retry, _previous_end)) {
    // Recover new speech without throwing away distinct words from the
    // first hypothesis.
    auto merged = reconcile(words, retry, _previous_end, _previous_end);
    _ambiguous = _ambiguous || merged.unresolved;
    _unverified_extent = _unverified_extent || merged.unverified_extent;
    return yx::ok(std::move(merged.words));
  }
  _missing_speech = true;
  return yx::ok(std::move(words));
}

yx::Result<void> Processor::_seal(Speech speech, bool final)
{
  const auto window_end = _base + _audio.size();
  const auto silence = _audio.size() - std::min<std::uint64_t>(speech.end, _audio.size());
  // On a verified pause, share only its tail. Active speech retains the
  // complete five seconds, including an unfinished word at the hard cut.
  const auto overlap = silence >= SILENCE ? std::min(OVERLAP, silence / 2) : OVERLAP;
  const auto next_base = final ? window_end : window_end - overlap;
  std::vector<Word> words;
  if (speech.end != 0) {
    YX_TRY(decoded, _decode_words(_audio, _base, speech));
    _missing_speech = _missing_speech || std::ranges::all_of(decoded, [](const Word& word) {
                        return std::ranges::all_of(
                            word.text, [](unsigned char ch) { return std::isspace(ch) != 0; });
                      });
    YX_TRY(recovered, _recover_tail(std::move(decoded), speech));
    words = std::move(recovered);
  }
  YX_TRY(_merge(std::move(words), next_base, final));
  if (final) {
    _base = window_end;
    _audio.clear();
    return yx::ok();
  }

  // A wholly silent window separates speech runs. Do not feed stale
  // conversation tokens into a new utterance after a long pause.
  if (speech.end == 0) {
    _history.clear();
    _history_bytes = 0;
    _history_tokens = 0;
  }
  const auto advance = next_base - _base;
  const auto margin = std::min(advance, REPLAY_MARGIN);
  _left_context.assign(_audio.begin() + static_cast<std::ptrdiff_t>(advance - margin),
                       _audio.begin() + static_cast<std::ptrdiff_t>(advance));
  _audio.erase(_audio.begin(), _audio.begin() + static_cast<std::ptrdiff_t>(advance));
  _base = next_base;
  _previous_end = window_end;
  _retained = _audio.size();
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
  // No seam exists before the first seal. Preserve the original VAD-enabled
  // whole-buffer decode for this bounded recording, using the loaded model.
  if (!_sealed && !_audio.empty() && _standalone) {
    YX_TRY(text, _standalone(_audio));
    _base += _audio.size();
    _audio.clear();
    return yx::ok(std::move(text));
  }
  // The retained overlap alone is already decoded. Do not infer it again.
  if (_sealed && _audio.size() == _retained) {
    for (const auto& word : _pending) {
      _commit(word);
    }
    _pending.clear();
    _base += _audio.size();
    _audio.clear();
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
  return yx::ok(take_committed());
}

} // namespace engine::transcription::rolling

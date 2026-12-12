#include "engine/transcription/rolling/reconcile.hpp"
#include "engine/transcription/rolling/rolling.hpp"
#include "engine/transcription/vad/speech.hpp"
#include "tests/rolling_fakes.hpp"
#include "tests/tests.hpp"

#include <algorithm>
#include <iostream>
#include <libassert/assert.hpp>
#include <system_error>
#include <vector>

namespace {

namespace rolling = engine::transcription::rolling;
using Words = std::vector<rolling::Word>;
using Purpose = rolling::DecodePurpose;

rolling::Speech _continuous(std::span<const float> audio)
{
  return rolling::Speech{.end = audio.size(),
                         .seconds = static_cast<double>(audio.size()) / rolling::RATE};
}

rolling::Speech _full_speech(std::span<const float> audio)
{
  return rolling::Speech{.end = audio.size(),
                         .seconds = static_cast<double>(audio.size()) / rolling::RATE,
                         .intervals = {{0, audio.size()}}};
}

Words _speech_words(std::span<const float> audio)
{
  Words words;
  for (std::uint64_t t = 0; t < audio.size(); t += rolling::RATE) {
    words.push_back({t, std::min<std::uint64_t>(t + rolling::RATE, audio.size()), " word", {2}});
  }
  return words;
}

void _comma_after_forty_five_seconds_recovers_during_recording()
{
  int calls = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt,
          const rolling::Speech&, Purpose purpose) {
        ++calls;
        if (calls == 1) {
          ASSERT(purpose == Purpose::primary);
          return ryx::ok(rolling_fakes::heard(Words{
              {0, audio.size(), ",", {99}}
          }));
        }
        if (calls == 2) {
          ASSERT(purpose == Purpose::independent);
          ASSERT(prompt.empty());
        }
        else {
          ASSERT(purpose == Purpose::primary);
          ASSERT(std::ranges::find(prompt, 99) == prompt.end());
        }
        return ryx::ok(rolling_fakes::heard(_speech_words(audio)));
      },
      _full_speech, {1});
  const auto sec = rolling::RATE;
  ASSERT(processor.append(std::vector<float>(45 * sec, 0.2F)).has_value());
  ASSERT(calls == 2);
  auto transcript = processor.take_committed();
  const auto prefix_coverage = processor.take_coverage();
  ASSERT(prefix_coverage.size() == 1);
  ASSERT(prefix_coverage.front().begin == 0);
  ASSERT(prefix_coverage.front().end == 25 * sec);
  ASSERT(prefix_coverage.front().state == rolling::CoverageState::recognized);
  transcript += processor.finish().value();
  ASSERT(calls == 3);
  ASSERT(engine::transcription::vad::content_units(transcript) == 45);
  ASSERT(!processor.missing_speech());
  ASSERT(processor.unresolved().empty());
  const auto tail_coverage = processor.take_coverage();
  ASSERT(tail_coverage.size() == 1);
  ASSERT(tail_coverage.front().begin == 25 * sec);
  ASSERT(tail_coverage.front().end == 45 * sec);
}

void _persistent_punctuation_is_never_committed()
{
  int calls = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt,
          const rolling::Speech&, Purpose purpose) {
        ++calls;
        if (purpose != Purpose::primary) {
          ASSERT(prompt.empty());
        }
        return ryx::ok(rolling_fakes::heard(Words{
            {0, audio.size(), "……。", {99}}
        }));
      },
      _full_speech);
  ASSERT(processor.append(std::vector<float>(45 * rolling::RATE, 0.2F)).has_value());
  ASSERT(processor.take_committed().empty());
  ASSERT(processor.finish().value().empty());
  ASSERT(processor.missing_speech());
  ASSERT(!processor.unresolved().empty());
  ASSERT(calls <= 16);
}

void _a_known_middle_gap_uses_only_local_inference()
{
  int calls = 0;
  const auto sec = rolling::RATE;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt,
          const rolling::Speech&, Purpose purpose) {
        ++calls;
        if (purpose == Purpose::primary) {
          auto words = _speech_words(audio);
          std::erase_if(words, [&](const rolling::Word& word) {
            return word.begin >= 8 * sec && word.begin < 13 * sec;
          });
          return ryx::ok(rolling_fakes::heard(std::move(words)));
        }
        ASSERT(purpose == Purpose::localized);
        ASSERT(prompt.empty());
        ASSERT(audio.size() < 12 * sec);
        // The local retry starts at a fractional-second offset. Use the
        // audio marker to reconstruct the original absolute word positions.
        const auto start = static_cast<std::uint64_t>(audio.front());
        Words words;
        const auto first = (start + sec - 1) / sec * sec;
        for (auto t = first; t + sec <= start + audio.size(); t += sec) {
          words.push_back({t - start, t + sec - start, " word", {2}});
        }
        return ryx::ok(rolling_fakes::heard(std::move(words)));
      },
      _full_speech);
  std::vector<float> audio(19 * sec);
  for (std::size_t i = 0; i < audio.size(); ++i) {
    audio[i] = static_cast<float>(i);
  }
  ASSERT(processor.append(audio).has_value());
  ASSERT(engine::transcription::vad::content_units(processor.finish().value()) == 19);
  ASSERT(calls == 2);
  ASSERT(!processor.missing_speech());
}

void _vad_negative_with_unreliable_text_is_not_success()
{
  int calls = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt,
          const rolling::Speech&, Purpose) {
        ASSERT(prompt.empty());
        return ryx::ok(rolling_fakes::heard(Words{
            {0, audio.size(), ++calls == 1 ? " you" : " thanks"}
        }));
      },
      [](std::span<const float>) {
        return rolling::Speech{.end = 0, .seconds = 0, .uncertain = true};
      },
      {1});
  ASSERT(processor.append(std::vector<float>(2 * rolling::RATE, 0.01F)).has_value());
  ASSERT(processor.finish().value().empty());
  ASSERT(calls == 2);
  ASSERT(processor.missing_speech());
}

void _two_correlated_hallucinations_cannot_overwrite_clipboard_text()
{
  int calls = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt,
          const rolling::Speech&, Purpose) {
        ++calls;
        ASSERT(prompt.empty());
        return ryx::ok(rolling_fakes::heard(Words{
            {0, audio.size(), " you"}
        }));
      },
      [](std::span<const float>) {
        return rolling::Speech{.end = 0, .seconds = 0, .uncertain = true};
      });
  ASSERT(processor.append(std::vector<float>(rolling::RATE / 2, 0.01F)).has_value());
  ASSERT(processor.finish().value().empty());
  ASSERT(calls == 2);
  ASSERT(processor.missing_speech());
}

void _short_genuine_word_is_accepted_without_retry()
{
  int calls = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t>, const rolling::Speech&,
          Purpose) {
        ++calls;
        return ryx::ok(rolling_fakes::heard(Words{
            {0, audio.size(), " yes"}
        }));
      },
      _full_speech);
  ASSERT(processor.append(std::vector<float>(rolling::RATE / 3, 0.1F)).has_value());
  ASSERT(processor.finish().value() == " yes");
  ASSERT(calls == 1);
  ASSERT(!processor.missing_speech());
}

void _punctuation_and_overlap_extensions_are_not_evidence()
{
  namespace vad = engine::transcription::vad;
  ASSERT(vad::content_units("……。،؛") == 0);
  ASSERT(vad::content_units("yes") == 1);
  ASSERT(vad::content_units("مرحبا") > 0);
  ASSERT(vad::looks_suspicious(",", 0.2));
  ASSERT(vad::looks_suspicious("hello", 30));
  ASSERT(!vad::retry_is_better(",", "hello", 30));
  const auto sec = rolling::RATE;
  const Words previous{
      {sec, 2 * sec, " anchor"}
  };
  const Words extending{
      {sec,     (2 * sec) + 1, " anchor"},
      {2 * sec, 3 * sec,       ","      }
  };
  ASSERT(!rolling::has_new_words(previous, extending, 2 * sec));
}

void _decode_failure_is_retried_and_marked_unresolved()
{
  int calls = 0;
  rolling::Processor processor(
      [&](std::span<const float>, std::span<const std::int32_t>, const rolling::Speech&,
          Purpose) -> ryx::Result<rolling::Hypothesis, std::error_code> {
        ++calls;
        return ryx::ok(rolling::Hypothesis{.words = {}, .inference_failed = true});
      },
      _continuous);
  ASSERT(processor.append(std::vector<float>(rolling::LIMIT)).has_value());
  ASSERT(processor.finish().value().empty());
  ASSERT(processor.missing_speech());
  ASSERT(calls == 8);
  ASSERT(processor.audio_end() == rolling::LIMIT);
}

void _cancellation_is_never_retried()
{
  int calls = 0;
  rolling::Processor processor(
      [&](std::span<const float>, std::span<const std::int32_t>, const rolling::Speech&,
          Purpose) -> ryx::Result<rolling::Hypothesis, std::error_code> {
        ++calls;
        return ryx::err(std::make_error_code(std::errc::operation_canceled));
      },
      _continuous);
  const auto result = processor.append(std::vector<float>(rolling::LIMIT));
  ASSERT(!result.has_value());
  ASSERT(result.error() == std::errc::operation_canceled);
  ASSERT(calls == 1);
}

} // namespace

void run_test_stream_recovery()
{
  _comma_after_forty_five_seconds_recovers_during_recording();
  _persistent_punctuation_is_never_committed();
  _a_known_middle_gap_uses_only_local_inference();
  _vad_negative_with_unreliable_text_is_not_success();
  _two_correlated_hallucinations_cannot_overwrite_clipboard_text();
  _short_genuine_word_is_accepted_without_retry();
  _punctuation_and_overlap_extensions_are_not_evidence();
  _decode_failure_is_retried_and_marked_unresolved();
  _cancellation_is_never_retried();
  std::cout << "test_stream_recovery passed\n";
}

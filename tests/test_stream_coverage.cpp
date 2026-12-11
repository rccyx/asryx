#include "engine/transcription/rolling/reconcile.hpp"
#include "engine/transcription/rolling/rolling.hpp"
#include "engine/transcription/vad/speech.hpp"
#include "tests/tests.hpp"

#include <algorithm>
#include <iostream>
#include <libassert/assert.hpp>
#include <vector>

namespace {

namespace rolling = engine::transcription::rolling;
using Words = std::vector<rolling::Word>;
using Purpose = rolling::DecodePurpose;

void _short_recording_uses_same_validated_pipeline()
{
  int calls = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t>, rolling::Speech,
          Purpose purpose) {
        ++calls;
        ASSERT(purpose == Purpose::primary);
        ASSERT(audio.size() == rolling::RATE / 2);
        ASSERT(audio.front() == 0.25F);
        ASSERT(audio.back() == -0.25F);
        return yx::ok(Words{
            {0, audio.size(), " yes"}
        });
      },
      [](std::span<const float> audio) {
        return yx::ok(rolling::Speech{.end = audio.size(), .seconds = 0.5});
      });
  ASSERT(processor.append(std::vector<float>(rolling::RATE / 4, 0.25F)).has_value());
  ASSERT(processor.append(std::vector<float>(rolling::RATE / 4, -0.25F)).has_value());
  ASSERT(calls == 0);
  ASSERT(processor.finish().value() == " yes");
  ASSERT(processor.audio_end() == rolling::RATE / 2);
  ASSERT(processor.finish().value().empty());
  ASSERT(calls == 1);
}

void _prompt_history_keeps_only_recent_complete_words()
{
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float>, std::span<const std::int32_t> prompt, rolling::Speech, Purpose) {
        if (++decodes == 1) {
          ASSERT(std::ranges::equal(prompt, std::vector<std::int32_t>{1}));
          Words words;
          for (int i = 0; i < 30; ++i) {
            words.push_back({0, rolling::RATE, " long_word", {2 + i}});
          }
          return yx::ok(std::move(words));
        }
        std::vector<std::int32_t> expected{1};
        // Each word is ten bytes. Retain exactly the latest 22 words.
        for (int i = 10; i < 32; ++i) {
          expected.push_back(i);
        }
        ASSERT(std::ranges::equal(prompt, expected));
        return yx::ok(Words{
            {5 * rolling::RATE, 6 * rolling::RATE, " final", {33}}
        });
      },
      [](std::span<const float> audio) {
        return yx::ok(rolling::Speech{.end = audio.size(), .seconds = 30.0});
      },
      {1});
  ASSERT(processor.append(std::vector<float>(31 * rolling::RATE)).has_value());
  ASSERT(processor.finish().has_value());
  ASSERT(decodes == 2);
}

void _missing_tail_is_reported_even_when_prefix_has_text()
{
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float>, std::span<const std::int32_t>, rolling::Speech, Purpose) {
        if (++decodes == 1) {
          return yx::ok(Words{
              {0, rolling::RATE, " prefix"}
          });
        }
        return yx::ok(Words{});
      },
      [](std::span<const float> audio) {
        return yx::ok(
            rolling::Speech{.end = audio.size(),
                            .seconds = static_cast<double>(audio.size()) / rolling::RATE});
      });

  const std::vector<float> audio(31 * rolling::RATE, 1.0F);
  ASSERT(processor.append(audio).has_value());
  ASSERT(processor.audio_end() == audio.size());
  ASSERT(processor.take_committed() == " prefix");
  ASSERT(!processor.missing_speech());
  const auto tail = processor.finish();
  ASSERT(tail.has_value());
  ASSERT(tail->empty());
  ASSERT(processor.missing_speech());
  ASSERT(processor.audio_end() == audio.size());
  ASSERT(decodes == 4);
}

void _collapsed_timestamps_cannot_discard_the_unseen_tail()
{
  const auto sec = rolling::RATE;
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t>, rolling::Speech,
          Purpose purpose) {
        ++decodes;
        if (purpose == Purpose::seam) {
          ASSERT(audio.size() == 9 * sec);
          return yx::ok(Words{
              {4 * sec, 5 * sec, " deployment"}
          });
        }
        if (decodes == 1) {
          return yx::ok(Words{
              {27 * sec, 28 * sec, " deployment"}
          });
        }
        // All words share a segment-wide timestamp. The last two may be
        // much later than the audio available to either the old window or
        // the local seam replay.
        return yx::ok(Words{
            {0, audio.size(), " another",    {}, false},
            {0, audio.size(), " npm",        {}, false},
            {0, audio.size(), " provenance", {}, false}
        });
      },
      [](std::span<const float> audio) {
        return yx::ok(rolling::Speech{.end = audio.size(), .seconds = 1.0});
      });
  ASSERT(processor.append(std::vector<float>(47 * sec)).has_value());
  ASSERT(processor.finish().value() == " another npm provenance");
  ASSERT(processor.audio_end() == 47 * sec);
  ASSERT(processor.unverified_extent());
  ASSERT(decodes == 3);
}

void _overlap_only_output_recovers_new_speech(bool recovered, bool collapsed)
{
  const auto sec = rolling::RATE;
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt, rolling::Speech,
          Purpose purpose) {
        ++decodes;
        if (decodes == 1) {
          ASSERT(purpose == Purpose::primary);
          return yx::ok(Words{
              {0, sec, " prefix", {2}},
              {28 * sec, 29 * sec, " anchor"}
          });
        }
        if (decodes == 2) {
          ASSERT(purpose == Purpose::primary);
          ASSERT(std::ranges::equal(prompt, std::vector<std::int32_t>{1, 2}));
          if (collapsed) {
            return yx::ok(Words{
                {0, audio.size(), " anchor", {}, false}
            });
          }
          return yx::ok(Words{
              {3 * sec, 4 * sec, " anchor"}
          });
        }
        ASSERT(purpose == Purpose::tail_retry);
        ASSERT(prompt.empty());
        if (recovered) {
          return yx::ok(Words{
              {3 * sec, 4 * sec, " anchor"    },
              {5 * sec, 6 * sec, " npm"       },
              {6 * sec, 8 * sec, " provenance"}
          });
        }
        return yx::ok(Words{
            {3 * sec, 4 * sec, " anchor"}
        });
      },
      [](std::span<const float> audio) {
        return yx::ok(rolling::Speech{.end = audio.size(), .seconds = 1.0});
      },
      {1});
  ASSERT(processor.append(std::vector<float>(33 * sec)).has_value());
  ASSERT(processor.take_committed() == " prefix");
  ASSERT(processor.finish().value() == (recovered ? " anchor npm provenance" : " anchor"));
  ASSERT(processor.audio_end() == 33 * sec);
  ASSERT(processor.missing_speech() == !recovered);
  ASSERT(decodes == 3);
}

void _silence_after_overlap_never_triggers_tail_recovery()
{
  const auto sec = rolling::RATE;
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float>, std::span<const std::int32_t>, rolling::Speech, Purpose purpose) {
        ASSERT(purpose == Purpose::primary);
        if (++decodes == 1) {
          return yx::ok(Words{
              {28 * sec, 29 * sec, " anchor"}
          });
        }
        return yx::ok(Words{
            {3 * sec, 4 * sec, " anchor"}
        });
      },
      [](std::span<const float> audio) {
        // The original window contains speech. A conservative VAD may
        // extend its segment into the trailing silence. The independent
        // inspection of the new samples must veto an unnecessary retry.
        const bool speech = std::ranges::any_of(audio, [](float sample) { return sample != 0; });
        return yx::ok(
            rolling::Speech{.end = speech ? audio.size() : 0, .seconds = speech ? 1.0 : 0.0});
      });
  ASSERT(processor.append(std::vector<float>(30 * sec, 1.0F)).has_value());
  ASSERT(processor.append(std::vector<float>(3 * sec, 0.0F)).has_value());
  ASSERT(processor.finish().value() == " anchor");
  ASSERT(!processor.missing_speech());
  ASSERT(decodes == 2);
}

void _seven_minutes_fifty_seconds_preserves_exact_final_words()
{
  const auto sec = rolling::RATE;
  constexpr std::uint64_t DURATION = 470;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t>, rolling::Speech,
          Purpose purpose) {
        ASSERT(purpose == Purpose::primary);
        ASSERT(audio.size() <= rolling::LIMIT);
        const auto start = static_cast<std::uint64_t>(audio.front());
        Words words;
        for (std::uint64_t i = 0; i < audio.size() / sec; ++i) {
          const auto absolute = start + i;
          const char* const ending = absolute == DURATION - 1 ? " provenance" : " word";
          words.push_back({i * sec, (i + 1) * sec, absolute == DURATION - 2 ? " npm" : ending});
        }
        return yx::ok(std::move(words));
      },
      [](std::span<const float> audio) {
        return yx::ok(
            rolling::Speech{.end = audio.size(),
                            .seconds = static_cast<double>(audio.size()) / rolling::RATE});
      });
  std::vector<float> audio(sec);
  std::string output;
  std::string expected;
  for (std::uint64_t i = 0; i < DURATION; ++i) {
    std::ranges::fill(audio, static_cast<float>(i));
    ASSERT(processor.append(audio).has_value());
    output += processor.take_committed();
    if (i < DURATION - 2) {
      expected += " word";
    }
  }
  expected += " npm provenance";
  output += processor.finish().value();
  ASSERT(output == expected);
  ASSERT(processor.audio_end() == DURATION * sec);
  ASSERT(!processor.missing_speech());
  ASSERT(!processor.unverified_extent());
}

void _silent_window_resets_stale_context()
{
  const auto sec = rolling::RATE;
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt, rolling::Speech,
          Purpose purpose) {
        ASSERT(purpose == Purpose::primary);
        ASSERT(std::ranges::equal(prompt, std::vector<std::int32_t>{1}));
        ++decodes;
        const auto end = decodes == 1 ? 10 * sec : audio.size();
        return yx::ok(Words{
            {end - sec, end, decodes == 1 ? " first" : " final", {2}}
        });
      },
      [](std::span<const float> audio) {
        const auto last =
            std::find_if(audio.rbegin(), audio.rend(), [](float sample) { return sample != 0.0F; });
        const auto end = static_cast<std::uint64_t>(audio.rend() - last);
        return yx::ok(rolling::Speech{.end = end, .seconds = end ? 1.0 : 0.0});
      },
      {1});
  std::vector<float> audio(63 * sec);
  std::fill_n(audio.begin(), 10 * sec, 1.0F);
  std::fill_n(audio.end() - 3 * sec, 3 * sec, 1.0F);
  ASSERT(processor.append(audio).has_value());
  ASSERT(processor.finish().value() == " first final");
  ASSERT(decodes == 2);
}

void _silence_advances_coverage_without_inference_or_missing_speech()
{
  rolling::Processor processor(
      [](std::span<const float>, std::span<const std::int32_t>, rolling::Speech, Purpose) {
        ASSERT(false);
        return yx::ok(Words{});
      },
      [](std::span<const float>) { return yx::ok(rolling::Speech{.end = 0, .seconds = 0.0}); });

  const std::vector<float> audio(45 * rolling::RATE);
  ASSERT(processor.append(audio).has_value());
  ASSERT(processor.audio_end() == audio.size());
  const auto transcript = processor.finish();
  ASSERT(transcript.has_value());
  ASSERT(transcript->empty());
  ASSERT(!processor.missing_speech());
  ASSERT(processor.audio_end() == audio.size());
}

yx::Result<rolling::Speech> _full_speech(std::span<const float> audio)
{
  return yx::ok(rolling::Speech{.end = audio.size(),
                                .seconds = static_cast<double>(audio.size()) / rolling::RATE,
                                .intervals = {{0, audio.size()}}});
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
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt, rolling::Speech,
          Purpose purpose) {
        ++calls;
        if (calls == 1) {
          ASSERT(purpose == Purpose::primary);
          return yx::ok(Words{
              {0, audio.size(), ",", {99}}
          });
        }
        if (calls == 2) {
          ASSERT(purpose == Purpose::independent);
          ASSERT(prompt.empty());
        }
        else {
          ASSERT(purpose == Purpose::primary);
          ASSERT(std::ranges::find(prompt, 99) == prompt.end());
        }
        return yx::ok(_speech_words(audio));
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
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt, rolling::Speech,
          Purpose purpose) {
        ++calls;
        if (purpose != Purpose::primary) {
          ASSERT(prompt.empty());
        }
        return yx::ok(Words{
            {0, audio.size(), "……。", {99}}
        });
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
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt, rolling::Speech,
          Purpose purpose) {
        ++calls;
        if (purpose == Purpose::primary) {
          auto words = _speech_words(audio);
          std::erase_if(words, [&](const rolling::Word& word) {
            return word.begin >= 8 * sec && word.begin < 13 * sec;
          });
          return yx::ok(std::move(words));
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
        return yx::ok(std::move(words));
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
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt, rolling::Speech,
          Purpose) {
        ASSERT(prompt.empty());
        return yx::ok(Words{
            {0, audio.size(), ++calls == 1 ? " you" : " thanks"}
        });
      },
      [](std::span<const float>) {
        return yx::ok(rolling::Speech{.end = 0, .seconds = 0, .uncertain = true});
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
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt, rolling::Speech,
          Purpose) {
        ++calls;
        ASSERT(prompt.empty());
        return yx::ok(Words{
            {0, audio.size(), " you"}
        });
      },
      [](std::span<const float>) {
        return yx::ok(rolling::Speech{.end = 0, .seconds = 0, .uncertain = true});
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
      [&](std::span<const float> audio, std::span<const std::int32_t>, rolling::Speech, Purpose) {
        ++calls;
        return yx::ok(Words{
            {0, audio.size(), " yes"}
        });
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
      {sec,     2 * sec + 1, " anchor"},
      {2 * sec, 3 * sec,     ","      }
  };
  ASSERT(!rolling::has_new_words(previous, extending, 2 * sec));
}

} // namespace

void run_test_stream_coverage()
{
  _short_recording_uses_same_validated_pipeline();
  _comma_after_forty_five_seconds_recovers_during_recording();
  _persistent_punctuation_is_never_committed();
  _a_known_middle_gap_uses_only_local_inference();
  _vad_negative_with_unreliable_text_is_not_success();
  _two_correlated_hallucinations_cannot_overwrite_clipboard_text();
  _short_genuine_word_is_accepted_without_retry();
  _punctuation_and_overlap_extensions_are_not_evidence();
  _prompt_history_keeps_only_recent_complete_words();
  _missing_tail_is_reported_even_when_prefix_has_text();
  _collapsed_timestamps_cannot_discard_the_unseen_tail();
  for (const bool collapsed : {false, true}) {
    _overlap_only_output_recovers_new_speech(true, collapsed);
    _overlap_only_output_recovers_new_speech(false, collapsed);
  }
  _silence_after_overlap_never_triggers_tail_recovery();
  _seven_minutes_fifty_seconds_preserves_exact_final_words();
  _silent_window_resets_stale_context();
  _silence_advances_coverage_without_inference_or_missing_speech();
  std::cout << "test_stream_coverage passed\n";
}

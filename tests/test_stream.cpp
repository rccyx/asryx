#include "engine/transcription/rolling/reconcile.hpp"
#include "engine/transcription/rolling/rolling.hpp"
#include "tests/tests.hpp"

#include <algorithm>
#include <iostream>
#include <libassert/assert.hpp>
#include <utility>

namespace {

namespace rolling = engine::transcription::rolling;
using Words = std::vector<rolling::Word>;
using Purpose = rolling::DecodePurpose;

yx::Result<rolling::Speech> _continuous(std::span<const float> audio)
{
  return yx::ok(rolling::Speech{.end = audio.size(),
                                .seconds = static_cast<double>(audio.size()) / rolling::RATE});
}

yx::Result<rolling::Speech> _nonzero_speech(std::span<const float> audio)
{
  const auto last =
      std::find_if(audio.rbegin(), audio.rend(), [](float sample) { return sample != 0.0F; });
  const auto end = static_cast<std::size_t>(audio.rend() - last);
  return yx::ok(rolling::Speech{.end = end, .seconds = static_cast<double>(end) / rolling::RATE});
}

void _three_hours_of_continuous_speech_preserves_repeated_words()
{
  constexpr std::uint64_t DURATION = std::uint64_t{3} * 60 * 60;
  std::uint64_t decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t>, rolling::Speech, Purpose) {
        ++decodes;
        ASSERT(audio.size() <= rolling::LIMIT);
        const auto start = static_cast<std::uint64_t>(audio.front());
        const auto seconds = audio.size() / rolling::RATE;
        Words words;
        for (std::uint64_t t = 0; t < seconds; ++t) {
          ASSERT(audio[t * rolling::RATE] == static_cast<float>(start + t));
          words.push_back({t * rolling::RATE, (t + 1) * rolling::RATE, " go"});
        }
        ASSERT(start + seconds <= DURATION);
        return yx::ok(std::move(words));
      },
      _continuous);

  std::vector<float> samples(rolling::RATE);
  std::string accumulated;
  for (std::uint64_t second = 0; second < DURATION; ++second) {
    std::ranges::fill(samples, static_cast<float>(second));
    ASSERT(processor.append(samples).has_value());
    accumulated += processor.take_committed();
  }
  // Inference must already have processed almost the entire session before stop.
  ASSERT(decodes == 431);
  const auto transcript = processor.finish();
  ASSERT(transcript.has_value());
  ASSERT(decodes == 432);
  ASSERT(processor.audio_end() == DURATION * rolling::RATE);
  ASSERT(!processor.missing_speech());
  std::string expected;
  for (std::uint64_t i = 0; i < DURATION; ++i) {
    expected += " go";
  }
  ASSERT(accumulated + *transcript == expected);
}

void _seals_on_silence_and_does_not_decode_overlap_twice()
{
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t>, rolling::Speech, Purpose) {
        ++decodes;
        ASSERT(audio.size() == rolling::TARGET);
        return yx::ok(Words{
            {0,                  rolling::RATE,      " first"},
            {18 * rolling::RATE, 19 * rolling::RATE, " last" }
        });
      },
      _nonzero_speech);
  const std::vector<float> speech(19 * rolling::RATE, 1.0F);
  const std::vector<float> silence(rolling::RATE, 0.0F);
  ASSERT(processor.append(speech).has_value());
  ASSERT(decodes == 0);
  ASSERT(processor.append(silence).has_value());
  ASSERT(decodes == 1);
  const auto transcript = processor.finish();
  ASSERT(transcript.has_value());
  ASSERT(*transcript == " first last");
  ASSERT(processor.audio_end() == rolling::TARGET);
  ASSERT(processor.finish().value().empty());
  ASSERT(decodes == 1);
}

void _overlap_reconciles_shifted_timestamps_and_carries_only_stable_context()
{
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float>, std::span<const std::int32_t> prompt, rolling::Speech, Purpose) {
        ++decodes;
        if (decodes == 1) {
          ASSERT(std::ranges::equal(prompt, std::vector<std::int32_t>{11, 12}));
          return yx::ok(Words{
              {0, rolling::RATE, " stable", {13}},
              {26 * rolling::RATE, 27 * rolling::RATE, " go"},
              {27 * rolling::RATE, 28 * rolling::RATE, " go"},
              {29 * rolling::RATE, 30 * rolling::RATE, " tail"}
          });
        }

        ASSERT(std::ranges::equal(prompt, std::vector<std::int32_t>{11, 12, 13}));
        return yx::ok(Words{
            {rolling::RATE + 1600,       (2 * rolling::RATE) + 1600, " go"   },
            {(2 * rolling::RATE) + 1600, (3 * rolling::RATE) + 1600, " go"   },
            {4 * rolling::RATE,          5 * rolling::RATE,          " tail" },
            {5 * rolling::RATE,          6 * rolling::RATE,          " final"}
        });
      },
      _continuous, {11, 12});

  const std::vector<float> speech(31 * rolling::RATE);
  ASSERT(processor.append(speech).has_value());
  ASSERT(decodes == 1);
  const auto transcript = processor.finish();
  ASSERT(transcript.has_value());
  ASSERT(*transcript == " stable go go tail final");
  ASSERT(decodes == 2);
}

void _speech_after_long_silence_survives_window_advance()
{
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t>, rolling::Speech, Purpose) {
        ++decodes;
        return yx::ok(Words{
            {audio.size() - rolling::RATE, audio.size(), " speech after silence"}
        });
      },
      _nonzero_speech);
  const std::vector<float> silence(60 * rolling::RATE);
  const std::vector<float> speech(rolling::RATE, 1.0F);
  ASSERT(processor.append(silence).has_value());
  ASSERT(decodes == 0);
  ASSERT(processor.append(speech).has_value());
  const auto transcript = processor.finish();
  ASSERT(transcript.has_value());
  ASSERT(*transcript == " speech after silence");
  ASSERT(processor.audio_end() == 61 * rolling::RATE);
  ASSERT(!processor.missing_speech());
  ASSERT(decodes == 1);
}

void _short_recording_decodes_at_finish()
{
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t>, rolling::Speech, Purpose) {
        ++decodes;
        ASSERT(audio.size() == rolling::RATE / 2);
        return yx::ok(Words{
            {0, audio.size(), " short recording"}
        });
      },
      _continuous);
  const std::vector<float> samples(rolling::RATE / 2);
  ASSERT(processor.append(samples).has_value());
  ASSERT(decodes == 0);
  const auto transcript = processor.finish();
  ASSERT(transcript.has_value());
  ASSERT(*transcript == " short recording");
  ASSERT(decodes == 1);
}

void _missing_overlap_hypothesis_keeps_previous_words()
{
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float>, std::span<const std::int32_t>, rolling::Speech, Purpose) {
        if (++decodes == 1) {
          return yx::ok(Words{
              {28 * rolling::RATE, 29 * rolling::RATE, " previous"}
          });
        }
        return yx::ok(Words{
            {5 * rolling::RATE, 6 * rolling::RATE, " new"}
        });
      },
      _continuous);
  const std::vector<float> samples(31 * rolling::RATE);
  ASSERT(processor.append(samples).has_value());
  const auto transcript = processor.finish();
  ASSERT(transcript.has_value());
  ASSERT(*transcript == " previous new");
}

// The old anchor-only merger dropped "not" when the other window omitted it.
void _unmatched_negation_survives_agreeing_anchors()
{
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float>, std::span<const std::int32_t>, rolling::Speech, Purpose) {
        const auto sec = rolling::RATE;
        if (++decodes == 1) {
          return yx::ok(Words{
              {26 * sec, (26 * sec) + 3000, " Do"    },
              {27 * sec, 28 * sec,          " deploy"}
          });
        }
        return yx::ok(Words{
            {sec,        sec + 3000, " Do"      },
            {sec + 4000, sec + 7000, " not"     },
            {2 * sec,    3 * sec,    " deploy"  },
            {5 * sec,    6 * sec,    " tomorrow"}
        });
      },
      _continuous);
  ASSERT(processor.append(std::vector<float>(31 * rolling::RATE)).has_value());
  ASSERT(processor.finish().value() == " Do not deploy tomorrow");
  ASSERT(decodes == 2);
}

void _conflicting_boundary_is_replayed_with_both_sides()
{
  const auto sec = rolling::RATE;
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt, rolling::Speech,
          Purpose purpose) {
        ++decodes;
        ASSERT((purpose == Purpose::seam) == (decodes == 3));
        if (decodes == 1) {
          return yx::ok(Words{
              {0, sec, " prefix", {17}},
              {27 * sec, 28 * sec, " production"}
          });
        }
        if (decodes == 2) {
          return yx::ok(Words{
              {2 * sec, 3 * sec, " staging"},
              {5 * sec, 6 * sec, " now"    }
          });
        }
        ASSERT(decodes == 3);
        ASSERT(audio.size() == 8 * sec);
        ASSERT(prompt.empty());
        return yx::ok(Words{
            {4 * sec, 5 * sec, " production"}
        });
      },
      _continuous, {11});
  ASSERT(processor.append(std::vector<float>(31 * sec)).has_value());
  ASSERT(processor.take_committed() == " prefix");
  ASSERT(processor.finish().value() == " production now");
  ASSERT(!processor.ambiguous());
  ASSERT(decodes == 3);
}

void _tied_boundary_preserves_a_coherent_hypothesis()
{
  const auto sec = rolling::RATE;
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float>, std::span<const std::int32_t>, rolling::Speech, Purpose) {
        if (++decodes == 1) {
          return yx::ok(Words{
              {27 * sec, 28 * sec, " production"}
          });
        }
        if (decodes == 2) {
          return yx::ok(Words{
              {2 * sec, 3 * sec, " staging"},
              {5 * sec, 6 * sec, " final"  }
          });
        }
        return yx::ok(Words{
            {4 * sec, 5 * sec, " unknown"}
        });
      },
      _continuous);
  ASSERT(processor.append(std::vector<float>(31 * sec)).has_value());
  const auto transcript = processor.finish();
  ASSERT(transcript.has_value());
  ASSERT(*transcript == " staging final" || *transcript == " production final");
  ASSERT(processor.ambiguous());
  ASSERT(!processor.missing_speech());
  ASSERT(decodes == 3);
}

void _collapsed_tail_timestamps_do_not_duplicate_a_matching_phrase()
{
  const auto sec = rolling::RATE;
  const Words old{
      {25 * sec, 26 * sec, " your"   },
      {26 * sec, 27 * sec, " country"},
      {27 * sec, 28 * sec, " can"    },
      {28 * sec, 29 * sec, " do"     }
  };
  const Words next{
      {25 * sec, 31 * sec, " your",    {}, false},
      {25 * sec, 31 * sec, " country", {}, false},
      {25 * sec, 31 * sec, " can",     {}, false},
      {25 * sec, 31 * sec, " do",      {}, false},
      {25 * sec, 31 * sec, " more",    {}, false}
  };
  const auto seam = rolling::reconcile(old, next, 27 * sec, 30 * sec);
  ASSERT(seam.words.size() == 5);
  ASSERT(seam.words.back().text == " more");
  ASSERT(!seam.ambiguous);
}

void _decode_failure_is_retried_and_marked_unresolved()
{
  int calls = 0;
  rolling::Processor processor(
      [&](std::span<const float>, std::span<const std::int32_t>, rolling::Speech,
          Purpose) -> yx::Result<Words> {
        ++calls;
        return yx::fail(yx::ErrorCode::transcription, "decode failed");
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
      [&](std::span<const float>, std::span<const std::int32_t>, rolling::Speech,
          Purpose) -> yx::Result<Words> {
        ++calls;
        return yx::fail(yx::ErrorCode::cancelled, "cancelled");
      },
      _continuous);
  const auto result = processor.append(std::vector<float>(rolling::LIMIT));
  ASSERT(!result.has_value());
  ASSERT(result.error().code == yx::ErrorCode::cancelled);
  ASSERT(calls == 1);
}

} // namespace

void run_test_stream()
{
  _three_hours_of_continuous_speech_preserves_repeated_words();
  _seals_on_silence_and_does_not_decode_overlap_twice();
  _overlap_reconciles_shifted_timestamps_and_carries_only_stable_context();
  _speech_after_long_silence_survives_window_advance();
  _short_recording_decodes_at_finish();
  _missing_overlap_hypothesis_keeps_previous_words();
  _unmatched_negation_survives_agreeing_anchors();
  _conflicting_boundary_is_replayed_with_both_sides();
  _tied_boundary_preserves_a_coherent_hypothesis();
  _collapsed_tail_timestamps_do_not_duplicate_a_matching_phrase();
  _decode_failure_is_retried_and_marked_unresolved();
  _cancellation_is_never_retried();
  std::cout << "test_stream passed\n";
}

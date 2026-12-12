#include "engine/transcription/rolling/rolling.hpp"
#include "tests/rolling_fakes.hpp"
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
      [&](std::span<const float> audio, std::span<const std::int32_t>, const rolling::Speech&,
          Purpose purpose) {
        ++calls;
        ASSERT(purpose == Purpose::primary);
        ASSERT(audio.size() == rolling::RATE / 2);
        ASSERT(audio.front() == 0.25F);
        ASSERT(audio.back() == -0.25F);
        return ryx::ok(rolling_fakes::heard(Words{
            {0, audio.size(), " yes"}
        }));
      },
      [](std::span<const float> audio) {
        return rolling::Speech{.end = audio.size(), .seconds = 0.5};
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
      [&](std::span<const float>, std::span<const std::int32_t> prompt, const rolling::Speech&,
          Purpose) {
        if (++decodes == 1) {
          ASSERT(std::ranges::equal(prompt, std::vector<std::int32_t>{1}));
          Words words;
          for (int i = 0; i < 30; ++i) {
            words.push_back({0, rolling::RATE, " long_word", {2 + i}});
          }
          return ryx::ok(rolling_fakes::heard(std::move(words)));
        }
        std::vector<std::int32_t> expected{1};
        // Each word is ten bytes. Retain exactly the latest 22 words.
        for (int i = 10; i < 32; ++i) {
          expected.push_back(i);
        }
        ASSERT(std::ranges::equal(prompt, expected));
        return ryx::ok(rolling_fakes::heard(Words{
            {5 * rolling::RATE, 6 * rolling::RATE, " final", {33}}
        }));
      },
      [](std::span<const float> audio) {
        return rolling::Speech{.end = audio.size(), .seconds = 30.0};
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
      [&](std::span<const float>, std::span<const std::int32_t>, const rolling::Speech&, Purpose) {
        if (++decodes == 1) {
          return ryx::ok(rolling_fakes::heard(Words{
              {0, rolling::RATE, " prefix"}
          }));
        }
        return ryx::ok(rolling_fakes::heard(Words{}));
      },
      [](std::span<const float> audio) {
        return rolling::Speech{.end = audio.size(),
                               .seconds = static_cast<double>(audio.size()) / rolling::RATE};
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
      [&](std::span<const float> audio, std::span<const std::int32_t>, const rolling::Speech&,
          Purpose purpose) {
        ++decodes;
        if (purpose == Purpose::seam) {
          ASSERT(audio.size() == 9 * sec);
          return ryx::ok(rolling_fakes::heard(Words{
              {4 * sec, 5 * sec, " deployment"}
          }));
        }
        if (decodes == 1) {
          return ryx::ok(rolling_fakes::heard(Words{
              {27 * sec, 28 * sec, " deployment"}
          }));
        }
        // All words share a segment-wide timestamp. The last two may be
        // much later than the audio available to either the old window or
        // the local seam replay.
        return ryx::ok(rolling_fakes::heard(Words{
            {0, audio.size(), " another",    {}, false},
            {0, audio.size(), " npm",        {}, false},
            {0, audio.size(), " provenance", {}, false}
        }));
      },
      [](std::span<const float> audio) {
        return rolling::Speech{.end = audio.size(), .seconds = 1.0};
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
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt,
          const rolling::Speech&, Purpose purpose) {
        ++decodes;
        if (decodes == 1) {
          ASSERT(purpose == Purpose::primary);
          return ryx::ok(rolling_fakes::heard(Words{
              {0, sec, " prefix", {2}},
              {28 * sec, 29 * sec, " anchor"}
          }));
        }
        if (decodes == 2) {
          ASSERT(purpose == Purpose::primary);
          ASSERT(std::ranges::equal(prompt, std::vector<std::int32_t>{1, 2}));
          if (collapsed) {
            return ryx::ok(rolling_fakes::heard(Words{
                {0, audio.size(), " anchor", {}, false}
            }));
          }
          return ryx::ok(rolling_fakes::heard(Words{
              {3 * sec, 4 * sec, " anchor"}
          }));
        }
        ASSERT(purpose == Purpose::tail_retry);
        ASSERT(prompt.empty());
        if (recovered) {
          return ryx::ok(rolling_fakes::heard(Words{
              {3 * sec, 4 * sec, " anchor"    },
              {5 * sec, 6 * sec, " npm"       },
              {6 * sec, 8 * sec, " provenance"}
          }));
        }
        return ryx::ok(rolling_fakes::heard(Words{
            {3 * sec, 4 * sec, " anchor"}
        }));
      },
      [](std::span<const float> audio) {
        return rolling::Speech{.end = audio.size(), .seconds = 1.0};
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
      [&](std::span<const float>, std::span<const std::int32_t>, const rolling::Speech&,
          Purpose purpose) {
        ASSERT(purpose == Purpose::primary);
        if (++decodes == 1) {
          return ryx::ok(rolling_fakes::heard(Words{
              {28 * sec, 29 * sec, " anchor"}
          }));
        }
        return ryx::ok(rolling_fakes::heard(Words{
            {3 * sec, 4 * sec, " anchor"}
        }));
      },
      [](std::span<const float> audio) {
        // The original window contains speech. A conservative VAD may
        // extend its segment into the trailing silence. The independent
        // inspection of the new samples must veto an unnecessary retry.
        const bool speech = std::ranges::any_of(audio, [](float sample) { return sample != 0; });
        return rolling::Speech{.end = speech ? audio.size() : 0, .seconds = speech ? 1.0 : 0.0};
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
      [&](std::span<const float> audio, std::span<const std::int32_t>, const rolling::Speech&,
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
        return ryx::ok(rolling_fakes::heard(std::move(words)));
      },
      [](std::span<const float> audio) {
        return rolling::Speech{.end = audio.size(),
                               .seconds = static_cast<double>(audio.size()) / rolling::RATE};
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
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt,
          const rolling::Speech&, Purpose purpose) {
        ASSERT(purpose == Purpose::primary);
        ASSERT(std::ranges::equal(prompt, std::vector<std::int32_t>{1}));
        ++decodes;
        const auto end = decodes == 1 ? 10 * sec : audio.size();
        return ryx::ok(rolling_fakes::heard(Words{
            {end - sec, end, decodes == 1 ? " first" : " final", {2}}
        }));
      },
      [](std::span<const float> audio) {
        const auto last =
            std::find_if(audio.rbegin(), audio.rend(), [](float sample) { return sample != 0.0F; });
        const auto end = static_cast<std::uint64_t>(audio.rend() - last);
        return rolling::Speech{.end = end, .seconds = end ? 1.0 : 0.0};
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
      [](std::span<const float>, std::span<const std::int32_t>, const rolling::Speech&, Purpose) {
        ASSERT(false);
        return ryx::ok(rolling_fakes::heard(Words{}));
      },
      [](std::span<const float>) { return rolling::Speech{.end = 0, .seconds = 0.0}; });

  const std::vector<float> audio(45 * rolling::RATE);
  ASSERT(processor.append(audio).has_value());
  ASSERT(processor.audio_end() == audio.size());
  const auto transcript = processor.finish();
  ASSERT(transcript.has_value());
  ASSERT(transcript->empty());
  ASSERT(!processor.missing_speech());
  ASSERT(processor.audio_end() == audio.size());
}

} // namespace

void run_test_stream_coverage()
{
  _short_recording_uses_same_validated_pipeline();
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

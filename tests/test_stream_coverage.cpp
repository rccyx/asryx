#include "engine/transcription/rolling/rolling.hpp"
#include "tests/tests.hpp"

#include <iostream>
#include <libassert/assert.hpp>
#include <vector>

namespace {

namespace rolling = engine::transcription::rolling;
using Words = std::vector<rolling::Word>;

void _unsealed_recording_uses_single_buffer_decode()
{
  int standalone_calls = 0;
  rolling::Processor processor(
      [](std::span<const float>, std::span<const std::int32_t>, rolling::Speech) {
        ASSERT(false);
        return yx::ok(Words{});
      },
      [](std::span<const float>) {
        ASSERT(false);
        return yx::ok(rolling::Speech{.end = 0, .seconds = 0.0});
      },
      {},
      [&](std::span<const float> audio) {
        ++standalone_calls;
        ASSERT(audio.size() == rolling::RATE / 2);
        ASSERT(audio.front() == 0.25F);
        ASSERT(audio.back() == -0.25F);
        return yx::ok(std::string(" yes"));
      });

  const std::vector<float> first(rolling::RATE / 4, 0.25F);
  const std::vector<float> last(rolling::RATE / 4, -0.25F);
  ASSERT(processor.append(first).has_value());
  ASSERT(processor.append(last).has_value());
  ASSERT(standalone_calls == 0);
  ASSERT(processor.finish().value() == " yes");
  ASSERT(processor.audio_end() == rolling::RATE / 2);
  ASSERT(processor.finish().value().empty());
  ASSERT(standalone_calls == 1);
}

void _missing_tail_is_reported_even_when_prefix_has_text()
{
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float>, std::span<const std::int32_t>, rolling::Speech) {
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
      },
      {},
      [](std::span<const float>) {
        ASSERT(false);
        return yx::ok(std::string{});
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
  ASSERT(decodes == 2);
}

void _silence_advances_coverage_without_inference_or_missing_speech()
{
  rolling::Processor processor(
      [](std::span<const float>, std::span<const std::int32_t>, rolling::Speech) {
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

} // namespace

void run_test_stream_coverage()
{
  _unsealed_recording_uses_single_buffer_decode();
  _missing_tail_is_reported_even_when_prefix_has_text();
  _silence_advances_coverage_without_inference_or_missing_speech();
  std::cout << "test_stream_coverage passed\n";
}

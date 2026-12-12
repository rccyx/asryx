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

void _silence_never_prepares_or_decodes()
{
  for (const auto size :
       {std::uint64_t{0}, rolling::RATE / 2, 2 * rolling::RATE, 45 * rolling::RATE})
  {
    int prepares = 0;
    int decodes = 0;
    rolling::Processor processor(
        [&](std::span<const float>, std::span<const std::int32_t>, const rolling::Speech&,
            rolling::DecodePurpose) {
          ++decodes;
          return ryx::ok(rolling_fakes::heard(Words{}));
        },
        [](std::span<const float>) { return rolling::Speech{.end = 0, .seconds = 0.0}; }, {},
        [&] {
          ++prepares;
          return ryx::ok(std::vector<std::int32_t>{1});
        });
    ASSERT(processor.append(std::vector<float>(size, 0.003F)).has_value());
    ASSERT(processor.finish().value().empty());
    ASSERT(prepares == 0);
    ASSERT(decodes == 0);
    ASSERT(!processor.missing_speech());
    ASSERT(processor.audio_end() == size);
    std::uint64_t end = 0;
    for (const auto& interval : processor.take_coverage()) {
      ASSERT(interval.begin == end);
      ASSERT(interval.state == rolling::CoverageState::likely_silence);
      end = interval.end;
    }
    ASSERT(end == size);
  }
}

void _model_is_prepared_once_and_recovery_keeps_prompt_free()
{
  int prepares = 0;
  int decodes = 0;
  rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt,
          const rolling::Speech&, rolling::DecodePurpose purpose) {
        ++decodes;
        ASSERT(prepares == 1);
        if (decodes == 1) {
          ASSERT(purpose == rolling::DecodePurpose::primary);
          ASSERT(std::ranges::equal(prompt, std::vector<std::int32_t>{1}));
          return ryx::ok(rolling_fakes::heard(Words{
              {0, audio.size(), ","}
          }));
        }
        if (decodes == 2) {
          ASSERT(purpose == rolling::DecodePurpose::independent);
          ASSERT(prompt.empty());
        }
        Words words;
        for (std::uint64_t begin = 0; begin < audio.size(); begin += rolling::RATE) {
          words.push_back(
              {begin, std::min<std::uint64_t>(begin + rolling::RATE, audio.size()), " word", {2}});
        }
        return ryx::ok(rolling_fakes::heard(std::move(words)));
      },
      [](std::span<const float> audio) {
        return rolling::Speech{.end = audio.size(),
                               .seconds = static_cast<double>(audio.size()) / rolling::RATE,
                               .intervals = {{0, audio.size()}}};
      },
      {},
      [&] {
        ++prepares;
        return ryx::ok(std::vector<std::int32_t>{1});
      });
  ASSERT(processor.append(std::vector<float>(45 * rolling::RATE, 0.2F)).has_value());
  ASSERT(processor.finish().has_value());
  ASSERT(prepares == 1);
  ASSERT(decodes == 3);
  ASSERT(!processor.missing_speech());
}

} // namespace

void run_test_stream_silence()
{
  _silence_never_prepares_or_decodes();
  _model_is_prepared_once_and_recovery_keeps_prompt_free();
  std::cout << "test_stream_silence passed\n";
}

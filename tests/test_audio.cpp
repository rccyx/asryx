#include "engine/audio/audio.hpp"
#include "engine/transcription/transcription.hpp"
#include "tests/audio/wav_fixture.hpp"
#include "tests/tests.hpp"

#include <cstdint>
#include <iostream>
#include <libassert/assert.hpp>
#include <string>
#include <system_error>
#include <vector>

namespace {

struct AudioCase
{
  std::string name;
  std::vector<std::uint8_t> wav;
  std::errc refused{};
  std::string_view tag{};
};

void test_reads_valid_wav_variants()
{
  const auto pcm = audio_test::sample_triplet();
  const std::vector<AudioCase> cases = {
      {.name = "pcm16",            .wav = audio_test::pcm16_wav(pcm)            },
      {.name = "padded chunk",     .wav = audio_test::wav_with_padded_chunk(pcm)},
      {.name = "extensible pcm16", .wav = audio_test::extensible_pcm16_wav(pcm) },
  };

  for (const auto& audio_case : cases) {
    const auto samples = audio_test::read_samples(audio_case.wav);

    ASSERT(samples.has_value(), audio_case.name);
    ASSERT(samples->size() == 3U, audio_case.name);
    ASSERT((*samples)[0] == -1.0F, audio_case.name);
    ASSERT((*samples)[1] == 0.0F, audio_case.name);
    ASSERT((*samples)[2] == 32767.0F / 32768.0F, audio_case.name);
  }
}

void test_rejects_invalid_wav_variants()
{
  const std::vector<std::int16_t> silence = {0};
  auto wrong_riff_size = audio_test::pcm16_wav(silence);
  audio_test::write_riff_size(wrong_riff_size, 4);
  auto zero_block_align = audio_test::pcm16_wav(silence);
  zero_block_align[32] = 0;
  zero_block_align[33] = 0;

  // a well formed file asryx can't use is unsupported, a broken one is malformed
  const std::vector<AudioCase> cases = {
      {.name = "empty file",
       .wav = {},
       .refused = std::errc::illegal_byte_sequence,
       .tag = "WavSizeInvalid"},
      {.name = "wrong sample rate",
       .wav = audio_test::pcm16_wav_at(8000, silence),
       .refused = std::errc::not_supported,
       .tag = "FormatInvalid"},
      {.name = "wrong riff size",
       .wav = wrong_riff_size,
       .refused = std::errc::illegal_byte_sequence,
       .tag = "RiffInvalid"},
      {.name = "zero block align",
       .wav = zero_block_align,
       .refused = std::errc::illegal_byte_sequence,
       .tag = "SampleDataInvalid"},
  };

  for (const auto& audio_case : cases) {
    const auto samples = audio_test::read_samples(audio_case.wav);

    ASSERT(!samples.has_value(), audio_case.name);
    std::visit(
        [&](const auto& failure) {
          ASSERT(failure.cause == audio_case.refused, audio_case.name);
          ASSERT(failure.tag() == audio_case.tag, audio_case.name);
        },
        samples.error());
  }

  engine::TranscriptionRequest request{};
  request.wav_path = "/does-not-exist/asryx.wav";
  request.model_path = "/does-not-exist/asryx.bin";
  const auto missing = engine::transcription::run(request);
  ASSERT(!missing.has_value());
  ASSERT(missing.error().operation == "WavOpenFailed");
  ASSERT(missing.error().path == request.wav_path);
  ASSERT(missing.error().cause == std::errc::no_such_file_or_directory);
}

} // namespace

void run_test_audio()
{
  test_reads_valid_wav_variants();
  test_rejects_invalid_wav_variants();

  std::cout << "test_audio passed\n";
}

#include "audio/wav_fixture.hpp"
#include "engine/transcription/transcription.hpp"
#include "harness/home.hpp"

#include <cstdint>
#include <libassert/assert.hpp>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

using Bytes = std::vector<std::uint8_t>;

const std::vector<std::int16_t> SILENCE = {0};

void assert_reads_triplet(const Bytes& wav)
{
  const harness::TemporaryHome home;
  const auto samples = audio_test::read_samples(wav);
  ASSERT(samples.has_value());
  const std::vector<float> triplet = {-1.0F, 0.0F, 32767.0F / 32768.0F};
  ASSERT(*samples == triplet);
}

struct Refusal
{
  std::string_view tag;
  std::errc cause;
};

void assert_refused(const Bytes& wav, Refusal expected)
{
  const harness::TemporaryHome home;
  const auto samples = audio_test::read_samples(wav);
  ASSERT(!samples.has_value());
  std::visit(
      [&](const auto& failure) {
        ASSERT(failure.tag() == expected.tag);
        ASSERT(failure.cause == expected.cause);
      },
      samples.error());
}

void pcm16_is_read()
{
  assert_reads_triplet(audio_test::pcm16_wav(audio_test::sample_triplet()));
}

void odd_sized_chunk_before_the_audio_is_stepped_over()
{
  assert_reads_triplet(audio_test::wav_with_padded_chunk(audio_test::sample_triplet()));
}

void extensible_pcm16_is_read()
{
  assert_reads_triplet(audio_test::extensible_pcm16_wav(audio_test::sample_triplet()));
}

void empty_file_is_malformed()
{
  assert_refused({}, {.tag = "WavSizeInvalid", .cause = std::errc::illegal_byte_sequence});
}

void other_sample_rates_are_unsupported()
{
  assert_refused(audio_test::pcm16_wav_at(8000, SILENCE),
                 {.tag = "FormatInvalid", .cause = std::errc::not_supported});
}

void wrong_riff_size_is_malformed()
{
  auto wav = audio_test::pcm16_wav(SILENCE);
  audio_test::write_riff_size(wav, 4);
  assert_refused(wav, {.tag = "RiffInvalid", .cause = std::errc::illegal_byte_sequence});
}

void zero_block_align_is_malformed()
{
  auto wav = audio_test::pcm16_wav(SILENCE);
  wav[32] = 0;
  wav[33] = 0;
  assert_refused(wav, {.tag = "SampleDataInvalid", .cause = std::errc::illegal_byte_sequence});
}

void missing_recording_names_the_file_and_errno()
{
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

int main()
{
  pcm16_is_read();
  odd_sized_chunk_before_the_audio_is_stepped_over();
  extensible_pcm16_is_read();
  empty_file_is_malformed();
  other_sample_rates_are_unsupported();
  wrong_riff_size_is_malformed();
  zero_block_align_is_malformed();
  missing_recording_names_the_file_and_errno();
}

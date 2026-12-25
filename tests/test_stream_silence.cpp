#include "tests/rolling_fakes.hpp"
#include "tests/tests.hpp"

#include <iostream>
#include <utility>

namespace {
using namespace rolling_fakes;

void digital_silence_never_invokes_whisper()
{
  Recording recording(80 * r::RATE);
  std::ranges::fill(recording.samples, 0.0F);
  unsigned calls = 0;
  auto jobs = recording.jobs(
      [&](r::DecodeInput) {
        ++calls;
        return ryx::ok(heard({}));
      },
      [](std::span<const float>) { return r::Speech{.end = 0, .seconds = 0}; });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.audio_end() == recording.samples.size());
  ASSERT(calls == 0);
}

void quiet_speech_survives_vad_miss()
{
  Recording recording(r::RATE);
  std::ranges::fill(recording.samples, 0.0001F);
  auto jobs = recording.jobs(
      [](r::DecodeInput) {
        return ryx::ok(heard({
            {0, r::RATE, " Thank you.", {}, true, 0.9F}
        }));
      },
      [](std::span<const float>) { return r::Speech{.end = 0, .seconds = 0}; });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript() == " Thank you.");
  ASSERT(jobs.unresolved().empty());
}

void doubtful_text_over_silence_is_dropped()
{
  Recording recording(20 * r::RATE);
  auto jobs = recording.jobs(
      [](r::DecodeInput input) {
        return ryx::ok(heard({
            {0, input.samples.size(), " Thank you.", {}, true, 0.4F}
        }));
      },
      [](std::span<const float>) { return r::Speech{.end = 0, .seconds = 0}; });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript().empty());
}

void noise_blip_in_silence_is_not_lost_speech()
{
  Recording recording(20 * r::RATE);
  auto jobs = recording.jobs(
      [](r::DecodeInput input) {
        ASSERT(input.purpose == r::DecodePurpose::primary);
        return ryx::ok(heard({}));
      },
      [first = true](std::span<const float>) mutable {
        if (!std::exchange(first, false)) {
          return r::Speech{.end = 0, .seconds = 0};
        }
        return r::Speech{.end = 3200, .seconds = 0.2, .intervals = {{0, 3200}}};
      });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.unresolved().empty());
}

void punctuation_without_speech_does_not_loop()
{
  Recording recording(20 * r::RATE);
  unsigned calls = 0;
  auto jobs = recording.jobs(
      [&](r::DecodeInput input) {
        ++calls;
        return ryx::ok(heard({
            {0, input.samples.size(), ","}
        }));
      },
      [](std::span<const float>) { return r::Speech{.end = 0, .seconds = 0}; });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(calls == 1);
  ASSERT(jobs.transcript().empty());
}

void silence_after_speech_does_not_block_delivery()
{
  Recording recording(45 * r::RATE);
  std::ranges::fill(std::span<float>(recording.samples).subspan(10 * r::RATE), 0.0001F);
  auto jobs = recording.jobs(
      [](r::DecodeInput input) {
        ASSERT(input.purpose == r::DecodePurpose::primary);
        if (input.audio.begin) {
          return ryx::ok(heard({
              {0, input.samples.size(), ","}
          }));
        }
        auto words = seconds(input);
        words.resize(10);
        return ryx::ok(heard(std::move(words)));
      },
      [](std::span<const float> pcm) {
        const auto quiet = std::ranges::find_if(pcm, [](float sample) { return sample <= 0.01F; });
        if (quiet == pcm.begin()) {
          return r::Speech{.end = 0, .seconds = 0};
        }
        return speech(pcm.first(static_cast<std::size_t>(quiet - pcm.begin())));
      });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript() == " w0 w1 w2 w3 w4 w5 w6 w7 w8 w9");
}

void detector_failure_keeps_every_decode_available()
{
  Recording recording(2 * r::RATE);
  auto jobs = recording.jobs(
      [](r::DecodeInput input) { return ryx::ok(heard(seconds(input))); },
      [](std::span<const float>) {
        return r::Speech{.end = 0, .seconds = 0, .uncertain = true, .detector_failed = true};
      });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript() == " w0 w1");
  ASSERT(jobs.unresolved().empty());
}

} // namespace

void run_test_stream_silence()
{
  digital_silence_never_invokes_whisper();
  quiet_speech_survives_vad_miss();
  doubtful_text_over_silence_is_dropped();
  noise_blip_in_silence_is_not_lost_speech();
  punctuation_without_speech_does_not_loop();
  silence_after_speech_does_not_block_delivery();
  detector_failure_keeps_every_decode_available();
  std::cout << "test_stream_silence passed\n";
}

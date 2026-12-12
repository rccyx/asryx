#include "audio/wav_fixture.hpp"
#include "engine/audio/wav/follow.hpp"
#include "platform/fs.hpp"
#include "runtime/context.hpp"
#include "tests/tests.hpp"

#include <fstream>
#include <iostream>
#include <libassert/assert.hpp>
#include <span>
#include <system_error>

namespace {

void _growing_wav_preserves_partial_samples()
{
  const auto path = runtime_test::runtime_file("follow.wav");
  const auto samples = audio_test::sample_triplet();
  auto bytes = audio_test::pcm16_wav(samples);
  audio_test::write_riff_size(bytes, 0xffffffffU);
  const auto header_size = bytes.size() - (samples.size() * 2);
  const std::span<const std::uint8_t> wav(bytes);
  {
    std::ofstream out(path, std::ios::binary);
    audio_test::write_bytes(out, wav.first(header_size));
  }
  auto follower = engine::audio::WavFollower::open(path);
  ASSERT(follower.has_value());
  {
    std::ofstream out(path, std::ios::binary | std::ios::app);
    audio_test::write_bytes(out, wav.subspan(header_size, 3));
  }
  const auto first = follower->read();
  ASSERT(first.has_value());
  ASSERT(first->size() == 1);
  ASSERT(follower->samples_read() == 1);
  ASSERT(!follower->complete());
  ASSERT((*first)[0] == static_cast<float>(samples[0]) / 32768.0F);
  {
    std::ofstream out(path, std::ios::binary | std::ios::app);
    audio_test::write_bytes(out, wav.subspan(header_size + 3, 1));
  }
  const auto second = follower->read();
  ASSERT(second.has_value());
  ASSERT(second->size() == 1);
  ASSERT((*second)[0] == static_cast<float>(samples[1]) / 32768.0F);
  ASSERT(follower->read()->empty());
  ASSERT(platform::safe_delete_file(path).has_value());
}

void _finalized_wav_drains_last_samples_without_reading_metadata()
{
  const auto path = runtime_test::runtime_file("follow-final.wav");
  const auto samples = audio_test::sample_triplet();
  auto bytes = audio_test::pcm16_wav(samples);
  const auto header = bytes.size() - (samples.size() * 2);
  {
    std::ofstream out(path, std::ios::binary);
    audio_test::write_bytes(out, std::span<const std::uint8_t>(bytes).first(header + 2));
  }
  auto follower = engine::audio::WavFollower::open(path);
  ASSERT(follower.has_value());
  const auto first = follower->read();
  ASSERT(first.has_value());
  ASSERT(first->size() == 1);
  ASSERT(follower->samples_read() == 1);
  ASSERT(!follower->complete());

  // a trailing LIST chunk is not PCM.
  const std::vector<std::uint8_t> metadata{'L', 'I', 'S', 'T', 4, 0, 0, 0, 'I', 'N', 'F', 'O'};
  bytes.insert(bytes.end(), metadata.begin(), metadata.end());
  audio_test::write_riff_size(bytes, static_cast<std::uint32_t>(bytes.size() - 8));
  {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    audio_test::write_bytes(out, bytes);
  }
  const auto tail = follower->read(true);
  ASSERT(tail.has_value());
  ASSERT(tail->size() == samples.size() - 1);
  ASSERT((*tail)[0] == static_cast<float>(samples[1]) / 32768.0F);
  ASSERT((*tail)[1] == static_cast<float>(samples[2]) / 32768.0F);
  const auto eof = follower->read(true);
  ASSERT(eof.has_value());
  ASSERT(eof->empty());
  ASSERT(follower->samples_read() == samples.size());
  ASSERT(follower->complete());
  ASSERT(platform::safe_delete_file(path).has_value());
}

void _live_reader_does_not_consume_finalized_metadata()
{
  const auto path = runtime_test::runtime_file("follow-live-metadata.wav");
  const auto samples = audio_test::sample_triplet();
  auto bytes = audio_test::pcm16_wav(samples);
  const std::vector<std::uint8_t> metadata{'L', 'I', 'S', 'T', 4, 0, 0, 0, 'I', 'N', 'F', 'O'};
  bytes.insert(bytes.end(), metadata.begin(), metadata.end());
  audio_test::write_riff_size(bytes, static_cast<std::uint32_t>(bytes.size() - 8));
  {
    std::ofstream out(path, std::ios::binary);
    audio_test::write_bytes(out, bytes);
  }
  auto follower = engine::audio::WavFollower::open(path);
  ASSERT(follower.has_value());
  ASSERT(follower->read()->size() == samples.size());
  ASSERT(follower->read()->empty());
  ASSERT(follower->read(true)->empty());
  ASSERT(follower->complete());
  ASSERT(platform::safe_delete_file(path).has_value());
}

void _truncated_finalized_wav_is_not_reported_as_complete()
{
  const auto path = runtime_test::runtime_file("follow-truncated.wav");
  auto bytes = audio_test::pcm16_wav(audio_test::sample_triplet());
  bytes.pop_back();
  {
    std::ofstream out(path, std::ios::binary);
    audio_test::write_bytes(out, bytes);
  }
  auto follower = engine::audio::WavFollower::open(path);
  ASSERT(follower.has_value());
  const auto final = follower->read(true);
  ASSERT(!final.has_value());
  ASSERT(final.error() == std::errc::illegal_byte_sequence);
  ASSERT(!follower->complete());
  ASSERT(follower->samples_read() == 0);
  ASSERT(platform::safe_delete_file(path).has_value());
}

void _recovery_drains_complete_remaining_samples_without_rereading_prefix()
{
  const auto path = runtime_test::runtime_file("follow-recovery.wav");
  const auto samples = audio_test::sample_triplet();
  auto bytes = audio_test::pcm16_wav(samples);
  const auto header = bytes.size() - (samples.size() * 2);
  audio_test::write_riff_size(bytes, 0xffffffffU);
  {
    std::ofstream out(path, std::ios::binary);
    audio_test::write_bytes(out, std::span<const std::uint8_t>(bytes).first(header + 2));
  }
  auto follower = engine::audio::WavFollower::open(path);
  ASSERT(follower.has_value());
  const auto first = follower->read();
  ASSERT(first.has_value());
  ASSERT(first->size() == 1);
  ASSERT(follower->samples_read() == 1);
  ASSERT(!follower->complete());
  ASSERT((*first)[0] == static_cast<float>(samples[0]) / 32768.0F);

  {
    std::ofstream out(path, std::ios::binary | std::ios::app);
    // two complete samples plus a torn byte.
    audio_test::write_bytes(out, std::span<const std::uint8_t>(bytes).subspan(header + 2));
    out.put('x');
  }
  ASSERT(!follower->read(true).has_value());
  ASSERT(follower->recover_tail().has_value());
  const auto tail = follower->read(true);
  ASSERT(tail.has_value());
  ASSERT(tail->size() == 2);
  ASSERT((*tail)[0] == static_cast<float>(samples[1]) / 32768.0F);
  ASSERT((*tail)[1] == static_cast<float>(samples[2]) / 32768.0F);
  const auto eof = follower->read(true);
  ASSERT(eof.has_value());
  ASSERT(eof->empty());
  ASSERT(follower->samples_read() == samples.size());
  ASSERT(follower->complete());
  ASSERT(follower->read_range(0, samples.size()).has_value());
  // recovery can only reread PCM the follower already read, anything else is refused
  ASSERT(follower->read_range(0, samples.size() + 1).error() == std::errc::result_out_of_range);
  ASSERT(follower->read_range(2, 2).error() == std::errc::result_out_of_range);
  ASSERT(platform::safe_delete_file(path).has_value());
}

} // namespace

void run_test_follow()
{
  std::filesystem::create_directories(runtime_test::runtime_dir());
  _growing_wav_preserves_partial_samples();
  _finalized_wav_drains_last_samples_without_reading_metadata();
  _live_reader_does_not_consume_finalized_metadata();
  _truncated_finalized_wav_is_not_reported_as_complete();
  _recovery_drains_complete_remaining_samples_without_rereading_prefix();
  std::cout << "test_follow passed\n";
}

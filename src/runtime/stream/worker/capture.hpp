#ifndef ASRYX_STREAM_WORKER_CAPTURE_HPP
#define ASRYX_STREAM_WORKER_CAPTURE_HPP

#include "engine/audio/wav/follow.hpp"
#include "engine/transcription/rolling/jobs.hpp"

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>

namespace runtime::stream::worker {

struct Transcript
{
  std::string warning;
};

class Capture final
{
private:
  std::filesystem::path _dir;
  std::optional<std::chrono::steady_clock::time_point> _missing_since;
  bool _notified = false;

  void _watch_recorder();

public:
  explicit Capture(std::filesystem::path dir);
  ryx::Result<engine::audio::WavFollower, std::error_code> open();
  ryx::Result<Transcript, engine::transcription::rolling::Fault>
  follow(engine::audio::WavFollower& wav, engine::transcription::rolling::Jobs& jobs);
};

} // namespace runtime::stream::worker

#endif

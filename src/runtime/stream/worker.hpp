#ifndef ASRYX_RUNTIME_STREAM_WORKER_HPP
#define ASRYX_RUNTIME_STREAM_WORKER_HPP

#include "config/config.hpp"
#include "engine/audio/wav/follow.hpp"
#include "engine/transcription/rolling/jobs.hpp"
#include "model/model.hpp"
#include "platform/fs.hpp"
#include "runtime/stream/worker/capture.hpp"
#include "runtime/transcription/plan.hpp"

#include <filesystem>
#include <ryx/ryx.hpp>
#include <string>

namespace runtime::stream::worker {

struct Live
{
  transcription::Plan plan;
  Capture capture;
  engine::audio::WavFollower wav;
};

ryx::Result<Live, platform::FileFault> open_recording(transcription::Plan& plan);
ryx::Result<Transcript, engine::transcription::rolling::Fault> follow(Live& live);
ryx::Result<void, platform::FileFault> publish(const std::filesystem::path& dir,
                                               const Transcript& transcript);

inline auto compute(std::filesystem::path dir)
{
  return config::read([dir] { return config::load_session(dir); })
      .next(model::validate_config)
      .next([dir](const config::Config& cfg) { return transcription::plan(dir, cfg); })
      .next<"RecordingUnopenable">(open_recording)
      .msg<"couldn't open the growing recording">()
      .next<"RollingFailed">(follow)
      .msg<"rolling transcription failed">()
      .next<"ResultUnpublished">(
          [dir](const Transcript& transcript) { return publish(dir, transcript); })
      .msg<"couldn't publish the rolling transcript">()
      .ctx(dir);
}

} // namespace runtime::stream::worker
#endif

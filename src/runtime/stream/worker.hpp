#ifndef ASRYX_RUNTIME_STREAM_WORKER_HPP
#define ASRYX_RUNTIME_STREAM_WORKER_HPP

#include "config/config.hpp"
#include "engine/audio/wav/follow.hpp"
#include "engine/engine.hpp"
#include "engine/transcription/rolling/jobs.hpp"
#include "model/model.hpp"
#include "platform/fs.hpp"
#include "runtime/stream/worker/capture.hpp"

#include <filesystem>
#include <ryx/ryx.hpp>
#include <string>

namespace runtime::stream::worker {

struct Plan
{
  std::filesystem::path dir;
  engine::TranscriptionRequest request;
};

// a recording that's open and being followed
struct Live
{
  Plan plan;
  Capture capture;
  engine::audio::WavFollower wav;
};

// fails with the configured model's name when it isn't installed
ryx::Result<Plan, std::string> plan_model(const std::filesystem::path& dir,
                                          const config::Config& cfg);
ryx::Result<Plan, std::filesystem::path> plan_vad(Plan& plan);
// a cancel while waiting for the WAV header fails with operation_canceled
ryx::Result<Live, platform::FileFault> open_recording(Plan& plan);
ryx::Result<Transcript, engine::transcription::rolling::Fault> follow(Live& live);
ryx::Result<void, platform::FileFault> publish(const std::filesystem::path& dir,
                                               const Transcript& transcript);

inline auto compute(std::filesystem::path dir)
{
  return ryx::run<"ConfigUnreadable">([dir] { return config::load_session(dir); })
      .msg<"couldn't read the config">()
      .next([](const config::Config& cfg) { return model::validate_config(cfg); })
      .next<"ModelNotInstalled">([dir](const config::Config& cfg) { return plan_model(dir, cfg); })
      .msg<"the model isn't installed, install it with asryx --model install">()
      .next<"VadModelMissing">(plan_vad)
      .msg<"the VAD model is missing, run ./package/install first">()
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

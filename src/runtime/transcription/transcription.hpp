#ifndef ASRYX_RUNTIME_TRANSCRIPTION_TRANSCRIPTION_HPP
#define ASRYX_RUNTIME_TRANSCRIPTION_TRANSCRIPTION_HPP

#include "config/config.hpp"
#include "engine/engine.hpp"
#include "model/model.hpp"
#include "platform/fs.hpp"
#include "platform/process.hpp"

#include <filesystem>
#include <optional>
#include <ryx/ryx.hpp>
#include <string>
#include <sys/types.h>
#include <system_error>
#include <vector>

namespace runtime::transcription {

// a transcript on its way to the clipboard and the pipe target
struct Delivery
{
  std::filesystem::path dir;
  std::string output;
  // keep the session afterwards, because the transcript may not cover the whole recording
  bool retain = false;
  bool partial = false;
  config::Config config;
  std::vector<std::string> clipboard;
  platform::ExitStatus copied;
  bool pipe_failed = false;
};

ryx::Result<Delivery, std::error_code> with_config(Delivery delivery);
// fails with XDG_SESSION_TYPE's value
ryx::Result<Delivery, std::string> with_clipboard(Delivery& delivery);
ryx::Result<Delivery, std::error_code> copy(Delivery& delivery);
ryx::Result<Delivery, platform::ExitStatus> copied(Delivery& delivery);
// a pipe target that runs and exits nonzero is the user's command failing, so it's
// recorded in the delivery and the transcript still counts as delivered
ryx::Result<Delivery, std::error_code> pipe(Delivery& delivery);
ryx::Result<void, platform::FileFault> conclude(Delivery& delivery);

inline auto deliver(Delivery delivery)
{
  return ryx::run<"ConfigUnreadable">(
             [delivery = std::move(delivery)] { return with_config(delivery); })
      .msg<"couldn't read the config">()
      .next<"ClipboardUnavailable">(with_clipboard)
      .msg<"no clipboard for this session type, asryx supports wayland and x11">()
      .next<"ClipboardFailed">(copy)
      .msg<"couldn't run the clipboard tool">()
      .next<"ClipboardRejected">(copied)
      .msg<"the clipboard tool failed, the transcript wasn't copied">()
      .next<"PipeFailed">(pipe)
      .msg<"couldn't run the pipe target">()
      .next<"DeliveryUnsettled">(conclude)
      .msg<"couldn't clean up after delivering">();
}

// the batch path, for a recorder that was started without a rolling worker
struct Batch
{
  std::filesystem::path dir;
  engine::TranscriptionRequest request;
};

ryx::Result<void, std::error_code> mark_transcribing(const std::filesystem::path& dir);
// fails with the configured model's name when it isn't installed
ryx::Result<Batch, std::string> plan_batch(const std::filesystem::path& dir,
                                           const config::Config& cfg);
ryx::Result<Batch, std::filesystem::path> plan_vad(Batch& batch);
ryx::Result<engine::Transcript, platform::FileFault> transcribe(const Batch& batch);
// nothing left to deliver once a cancel, an empty transcript or an unreliable one is settled
ryx::Result<std::optional<Delivery>, platform::FileFault> settle(const std::filesystem::path& dir,
                                                                 engine::Transcript& transcript);

inline auto stop_and_transcribe(const std::filesystem::path& dir, pid_t recorder)
{
  return ryx::run<"RecorderUnstoppable">(
             [recorder] { return engine::stop_recording(recorder).transform([](int) {}); })
      .msg<"the recorder didn't stop, the recording is kept">()
      .next<"StateUnwritable">([dir] { return mark_transcribing(dir); })
      .msg<"couldn't record the transcribing state">()
      .next<"ConfigUnreadable">(config::load_config)
      .msg<"couldn't read the config">()
      .next<"ModelNotInstalled">([dir](const config::Config& cfg) { return plan_batch(dir, cfg); })
      .msg<"the model isn't installed, install it with asryx --model install">()
      .next<"VadModelMissing">(plan_vad)
      .msg<"the VAD model is missing, run ./package/install first">()
      .next<"RecordingUntranscribable">(transcribe)
      .msg<"couldn't transcribe the recording">()
      .next<"SessionUnsettled">(
          [dir](engine::Transcript& transcript) { return settle(dir, transcript); })
      .msg<"couldn't settle the transcription session">()
      .ctx(dir);
}

} // namespace runtime::transcription

#endif // ASRYX_RUNTIME_TRANSCRIPTION_TRANSCRIPTION_HPP

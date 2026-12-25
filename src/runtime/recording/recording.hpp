#ifndef ASRYX_RUNTIME_RECORDING_RECORDING_HPP
#define ASRYX_RUNTIME_RECORDING_RECORDING_HPP

#include "config/config.hpp"
#include "constants/constants.hpp"
#include "engine/engine.hpp"
#include "model/model.hpp"
#include "platform/process.hpp"
#include "platform/report.hpp"
#include "runtime/session/session.hpp"
#include "runtime/session/storage.hpp"
#include "runtime/stream/stream.hpp"
#include "runtime/transcription/plan.hpp"

#include <filesystem>
#include <optional>
#include <ryx/ryx.hpp>
#include <string>
#include <sys/types.h>
#include <system_error>

namespace runtime::recording {

struct Exited
{
  pid_t pid = 0;
  std::optional<platform::ExitStatus> status;
};

inline std::string describe(const Exited& exited)
{
  const auto pid = "recorder " + std::to_string(exited.pid);
  return exited.status ? pid + " " + platform::describe(*exited.status) : pid + " is gone";
}

// nothing on disk points at this recorder, so stop it now or never
inline auto abandon(pid_t recorder)
{
  return [recorder](std::error_code cause) -> ryx::Result<void, std::error_code> {
    (void)engine::stop_recording(recorder);
    return ryx::err(cause);
  };
}

inline auto prepare(const std::filesystem::path& dir, const config::Config& cfg)
{
  return transcription::plan(dir, cfg)
      .next<"SessionUnprepared">([dir, cfg](const transcription::Plan&) {
        return session::prepare(dir).and_then([&] { return config::save_session(dir, cfg); });
      })
      .msg<"couldn't prepare the session directory">();
}

inline auto start(const std::filesystem::path& dir)
{
  return config::read(config::load_config)
      .next(model::validate_config)
      .next([dir](const config::Config& cfg) { return prepare(dir, cfg); })
      .next<"RecorderUnavailable">([dir] {
        return engine::start_recording(session::recorder_wav_path(dir).string(),
                                       session::recorder_error_path(dir).string());
      })
      .msg<"couldn't start pw-record or arecord">()
      .next<"RecorderExited">([](pid_t recorder) -> ryx::Result<pid_t, Exited> {
        if (platform::is_process_running(recorder)) {
          return ryx::ok(recorder);
        }
        const auto status = platform::wait_process(recorder);
        return ryx::err(
            Exited{.pid = recorder, .status = status ? std::optional(*status) : std::nullopt});
      })
      .msg<"the recorder exited right after starting, check the microphone">()
      .next<"RecorderPidWriteFailed">([dir](pid_t recorder) {
        return session::write_recorder_pid(dir, recorder)
            .or_else(abandon(recorder))
            .transform([recorder] { return recorder; });
      })
      .msg<"couldn't save the recorder identity">()
      .next<"SessionUnwritable">([dir](pid_t recorder) {
        return session::write_state(dir, constants::runtime::recording_state)
            .or_else(abandon(recorder))
            .transform([recorder] { return recorder; });
      })
      .msg<"couldn't record the session state">()
      .next<"WorkerUnstarted">(
          [dir](pid_t recorder) { return stream::start(dir, recorder).or_else(abandon(recorder)); })
      .msg<"couldn't start the rolling worker">()
      .ctx(dir);
}

} // namespace runtime::recording

#endif // ASRYX_RUNTIME_RECORDING_RECORDING_HPP

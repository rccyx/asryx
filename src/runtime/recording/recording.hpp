#ifndef ASRYX_RUNTIME_RECORDING_RECORDING_HPP
#define ASRYX_RUNTIME_RECORDING_RECORDING_HPP

#include "config/config.hpp"
#include "model/model.hpp"
#include "platform/process.hpp"
#include "runtime/session/storage.hpp"

#include <filesystem>
#include <optional>
#include <ryx/ryx.hpp>
#include <string>
#include <sys/types.h>
#include <system_error>

namespace runtime::recording {

// a missing pw-record and arecord fails with no_such_file_or_directory
ryx::Result<pid_t, std::error_code> start_recorder(const std::filesystem::path& dir);
// a recorder that died before it could be handed over, and how it went if we could tell
struct Exited
{
  pid_t pid = 0;
  std::optional<platform::ExitStatus> status;
};

std::string describe(const Exited& exited);

ryx::Result<pid_t, Exited> still_running(pid_t recorder);
// the recorder is stopped again on failure, since nothing else could find it
ryx::Result<pid_t, std::error_code> record_pid(const std::filesystem::path& dir, pid_t recorder);
ryx::Result<pid_t, std::error_code> record_state(const std::filesystem::path& dir, pid_t recorder);
ryx::Result<void, std::error_code> start_worker(const std::filesystem::path& dir, pid_t recorder);

inline auto start(const std::filesystem::path& dir)
{
  return ryx::run<"ConfigUnreadable">(config::load_config)
      .msg<"couldn't read the config">()
      .next([](const config::Config& cfg) { return model::validate_config(cfg); })
      .next<"ModelNotInstalled">([](const config::Config& cfg) {
        return model::installed_model(cfg.model).transform(
            [&](const std::filesystem::path&) { return cfg; });
      })
      .msg<"the model isn't installed, install it with asryx --model install">()
      .next<"VadModelMissing">([](const config::Config& cfg) {
        return model::installed_vad_model().transform(
            [&](const std::filesystem::path&) { return cfg; });
      })
      .msg<"the VAD model is missing, run ./package/install first">()
      .next<"SessionUnprepared">([dir](const config::Config& cfg) {
        return session::prepare(dir).and_then([&] { return config::save_session(dir, cfg); });
      })
      .msg<"couldn't prepare the session directory">()
      .next<"RecorderUnavailable">([dir] { return start_recorder(dir); })
      .msg<"couldn't start pw-record or arecord">()
      .next<"RecorderExited">(still_running)
      .msg<"the recorder exited right after starting, check the microphone">()
      .next<"RecorderPidWriteFailed">([dir](pid_t recorder) { return record_pid(dir, recorder); })
      .msg<"couldn't save the recorder identity">()
      .next<"SessionUnwritable">([dir](pid_t recorder) { return record_state(dir, recorder); })
      .msg<"couldn't record the session state">()
      .next<"WorkerUnstarted">([dir](pid_t recorder) { return start_worker(dir, recorder); })
      .msg<"couldn't start the rolling worker">()
      .ctx(dir);
}

} // namespace runtime::recording

#endif // ASRYX_RUNTIME_RECORDING_RECORDING_HPP

#include "runtime/recording/recording.hpp"

#include "constants/constants.hpp"
#include "engine/engine.hpp"
#include "platform/process.hpp"
#include "platform/report.hpp"
#include "runtime/session/session.hpp"
#include "runtime/stream/stream.hpp"

namespace runtime::recording {

namespace {

// the recorder is gone from every file, so only this pid can still stop it. its own
// stop failing changes nothing about the failure that brought us here
template <class Error> ryx::Result<void, Error> _abandon(pid_t recorder, Error cause)
{
  (void)engine::stop_recording(recorder);
  return ryx::err(cause);
}

} // namespace

ryx::Result<pid_t, std::error_code> start_recorder(const std::filesystem::path& dir)
{
  return engine::start_recording(session::recorder_wav_path(dir).string(),
                                 session::recorder_error_path(dir).string());
}

std::string describe(const Exited& exited)
{
  const auto pid = "recorder " + std::to_string(exited.pid);
  return exited.status ? pid + " " + platform::describe(*exited.status) : pid + " is gone";
}

ryx::Result<pid_t, Exited> still_running(pid_t recorder)
{
  if (platform::is_process_running(recorder)) {
    return ryx::ok(recorder);
  }
  // it's our own child, so reaping it says how it ended
  const auto status = platform::wait_process(recorder);
  return ryx::err(
      Exited{.pid = recorder, .status = status ? std::optional(*status) : std::nullopt});
}

ryx::Result<pid_t, std::error_code> record_pid(const std::filesystem::path& dir, pid_t recorder)
{
  return session::write_recorder_pid(dir, recorder)
      .or_else([recorder](std::error_code cause) { return _abandon(recorder, cause); })
      .transform([recorder] { return recorder; });
}

ryx::Result<pid_t, std::error_code> record_state(const std::filesystem::path& dir, pid_t recorder)
{
  return session::write_state(dir, constants::runtime::recording_state)
      .or_else([recorder](std::error_code cause) { return _abandon(recorder, cause); })
      .transform([recorder] { return recorder; });
}

ryx::Result<void, std::error_code> start_worker(const std::filesystem::path& dir, pid_t recorder)
{
  return stream::start(dir, recorder).or_else([recorder](std::error_code cause) {
    return _abandon(recorder, cause);
  });
}

} // namespace runtime::recording

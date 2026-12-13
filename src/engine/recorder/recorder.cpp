#include "engine/recorder/recorder.hpp"

#include "platform/process.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <vector>

namespace engine::recorder {

namespace {

bool _wait_until_exited(pid_t pid)
{
  for (int attempt = 0; attempt < 100; ++attempt) {
    int status = 0;
    const pid_t result = waitpid(pid, &status, WNOHANG);
    if (result == pid) {
      return true;
    }

    if (result == -1) {
      const int error = errno;
      if (error == EINTR) {
        continue;
      }
      if (error != ECHILD) {
        return false;
      }
      // ECHILD means the recorder isn't our child, so only /proc can tell if it's gone
      if (!platform::is_process_running(pid)) {
        return true;
      }
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }

  return false;
}

// pw-record when it's there, arecord otherwise. neither installed surfaces as
// ENOENT when the spawn tries arecord
std::vector<std::string> _command(const std::string& wav_path)
{
  if (platform::command_exists("pw-record")) {
    return {"pw-record", "--format=s16", "--rate=16000", "--channels=1", wav_path};
  }

  return {"arecord", "-q", "-t", "wav", "-f", "S16_LE", "-c", "1", "-r", "16000", wav_path};
}

ryx::Result<bool, std::error_code> _signal_and_wait(pid_t pid, int signal)
{
  return platform::stop_process(pid, signal).transform([pid] { return _wait_until_exited(pid); });
}

} // namespace

ryx::Result<pid_t, std::error_code> start(const std::string& wav_path, const std::string& err_path)
{
  return platform::spawn_process_background(_command(wav_path), err_path);
}

ryx::Result<int, std::error_code> stop(pid_t pid)
{
  // escalate one signal at a time, so a recorder gets the chance to finalize its WAV
  for (const int signal : {SIGINT, SIGTERM, SIGKILL}) {
    auto exited = _signal_and_wait(pid, signal);
    if (!exited || *exited) {
      return exited.transform([signal](bool) { return signal; });
    }
  }

  return ryx::err(std::make_error_code(std::errc::timed_out));
}

} // namespace engine::recorder

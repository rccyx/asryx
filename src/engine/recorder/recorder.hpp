#ifndef ASRYX_ENGINE_RECORDER_HPP
#define ASRYX_ENGINE_RECORDER_HPP

#include <ryx/result.hpp>
#include <string>
#include <sys/types.h> // IWYU pragma: keep  // pid_t
#include <system_error>

namespace engine::recorder {

ryx::Result<pid_t, std::error_code> start(const std::string& wav_path, const std::string& err_path);
ryx::Result<int, std::error_code> stop(pid_t pid);

} // namespace engine::recorder

#endif // ASRYX_ENGINE_RECORDER_HPP

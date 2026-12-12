#ifndef ASRYX_PLATFORM_PROCESS_EXEC_HPP
#define ASRYX_PLATFORM_PROCESS_EXEC_HPP

#include <functional>
#include <ryx/result.hpp>
#include <string>
#include <sys/types.h>
#include <system_error>
#include <vector>

namespace platform::process_detail {

// copies errno before anything else can overwrite it
std::error_code last_error();
std::vector<char*> build_argv(const std::vector<std::string>& argv);
void redirect_stdout_to_devnull();
void redirect_stderr_to_file(const std::string& path);
ryx::Result<void, std::error_code> close_fd(int fd);
ryx::Result<void, std::error_code> write_all(int fd, const std::string& input);
// forks, runs prepare in the child, then execs. a child that never reaches the
// program reports its errno back, so a missing command fails here as ENOENT
ryx::Result<pid_t, std::error_code> launch(const std::vector<std::string>& argv,
                                           const std::function<void()>& prepare);

} // namespace platform::process_detail

#endif // ASRYX_PLATFORM_PROCESS_EXEC_HPP

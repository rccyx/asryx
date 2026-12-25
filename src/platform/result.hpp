#ifndef ASRYX_PLATFORM_RESULT_HPP
#define ASRYX_PLATFORM_RESULT_HPP

#include <cerrno>
#include <ryx/result.hpp>
#include <system_error>

namespace platform {

inline ryx::Result<int, std::error_code> sys(int result)
{
  if (result == -1) {
    return ryx::err(std::error_code(errno, std::system_category()));
  }

  return ryx::ok(result);
}

template <class Call> ryx::Result<void, std::error_code> checked(Call&& call)
{
  std::error_code error;
  call(error);
  if (error) {
    return ryx::err(error);
  }

  return ryx::ok();
}

} // namespace platform

#endif // ASRYX_PLATFORM_RESULT_HPP

#ifndef ASRYX_PLATFORM_EXIT_HPP
#define ASRYX_PLATFORM_EXIT_HPP

#include <sysexits.h>

namespace platform {

// the exit status contract. hotkey scripts branch on these, so main translates a
// failure into one of them once, and nothing below main returns a bare integer
enum class Exit : int
{
  ok = EX_OK,
  usage = EX_USAGE,
  data = EX_DATAERR,
  no_input = EX_NOINPUT,
  unavailable = EX_UNAVAILABLE,
  software = EX_SOFTWARE,
  io = EX_IOERR,
  no_permission = EX_NOPERM,
  config = EX_CONFIG,
};

} // namespace platform

#endif // ASRYX_PLATFORM_EXIT_HPP

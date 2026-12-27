#ifndef ASRYX_RUNTIME_RUNTIME_HPP
#define ASRYX_RUNTIME_RUNTIME_HPP

#include "platform/exit.hpp"

#include <string>

namespace runtime {

std::string status();
platform::Exit toggle();
platform::Exit cancel();
platform::Exit run_worker();

} // namespace runtime

#endif // ASRYX_RUNTIME_RUNTIME_HPP

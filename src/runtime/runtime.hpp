#ifndef ASRYX_RUNTIME_RUNTIME_HPP
#define ASRYX_RUNTIME_RUNTIME_HPP

#include "platform/exit.hpp"

#include <string>

namespace runtime {

// each of these is a boundary: it reports its own failures, recovers the session,
// and answers with the exit status

std::string status();
platform::Exit toggle();
platform::Exit cancel();
platform::Exit run_worker();

} // namespace runtime

#endif // ASRYX_RUNTIME_RUNTIME_HPP

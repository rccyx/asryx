#ifndef ASRYX_APP_APP_HPP
#define ASRYX_APP_APP_HPP

#include "platform/exit.hpp"

#include <string>
#include <vector>

namespace app {

platform::Exit run(const std::vector<std::string>& args);

} // namespace app

#endif // ASRYX_APP_APP_HPP

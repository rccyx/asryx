#include "constants/constants.hpp"
#include "engine/engine.hpp"
#include "platform/process.hpp"

#include <cstdlib>
#include <string>

namespace engine {

ryx::Result<std::vector<std::string>, std::string> clipboard_command()
{
  const char* const session = std::getenv("XDG_SESSION_TYPE");
  const std::string session_type = session != nullptr ? session : "";
  if (session_type == "wayland") {
    return ryx::ok(std::vector<std::string>{"wl-copy"});
  }

  if (session_type == "x11") {
    return ryx::ok(std::vector<std::string>{"xclip", "-selection", "clipboard"});
  }

  return ryx::err(session_type);
}

ryx::Result<platform::ExitStatus, std::error_code>
copy_to_clipboard(const std::vector<std::string>& command, const std::string& text)
{
  return platform::run_process_with_stdin(command, text);
}

void notify(std::string_view message)
{
  if (!platform::command_exists("notify-send")) {
    return;
  }

  // the popup is the only channel this failure could be reported on, so it ends here
  const auto shown = platform::run_process_blocking(
      {"notify-send", std::string(constants::app_name), std::string(message)});
  (void)shown;
}

} // namespace engine

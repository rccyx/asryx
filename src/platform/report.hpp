#ifndef ASRYX_PLATFORM_REPORT_HPP
#define ASRYX_PLATFORM_REPORT_HPP

#include "platform/fs.hpp"
#include "platform/process.hpp"

#include <filesystem>
#include <string>
#include <system_error>
#include <tuple>

namespace platform {

std::string describe(const std::error_code& cause);
std::string describe(const ExitStatus& status);
std::string describe(const FileFault& fault);
std::string describe(const std::filesystem::path& path);
std::string describe(const std::string& value);
std::string describe(std::string_view value);

template <class... Fields> std::string describe(const std::tuple<Fields...>& context)
{
  std::string text;
  std::apply([&text](const auto&... field) { ((text += "\n  in " + describe(field)), ...); },
             context);
  return text;
}

template <class Failure> std::string render(const Failure& failure)
{
  std::string text = "error: ";
  text += failure.msg().empty() ? std::string(failure.tag()) : std::string(failure.msg());
  text += ": " + describe(failure.cause);
  text += " [" + std::string(failure.tag()) + "]";
  text += describe(failure.ctx);
  return text;
}

} // namespace platform

#endif // ASRYX_PLATFORM_REPORT_HPP

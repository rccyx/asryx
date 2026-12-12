#include "config/config.hpp"

#include "platform/fs.hpp"

#include <filesystem>
#include <sstream>
#include <string>

namespace config {

namespace {

std::filesystem::path _path()
{
  return platform::get_home_relative_path(std::string(constants::config::file_name));
}

Config _parse(const std::string& text)
{
  Config config;
  std::istringstream lines(text);
  std::string line;
  while (std::getline(lines, line)) {
    const auto pos = line.find('=');
    if (line.empty() || line[0] == '#' || pos == std::string::npos) {
      continue;
    }

    const std::string key = line.substr(0, pos);
    std::string value = line.substr(pos + 1);
    if (key == constants::config::model_key) {
      config.model = std::move(value);
    }
    else if (key == constants::config::language_key) {
      config.language = std::move(value);
    }
    else if (key == constants::config::pipe_to_key) {
      config.pipe_to = std::move(value);
    }
    else if (key == constants::config::prompt_key) {
      config.prompt = std::move(value);
    }
  }

  return config;
}

} // namespace

ryx::Result<Config, std::error_code> load_config()
{
  return platform::read_file(_path()).transform(_parse).or_else(
      [](std::error_code error) -> ryx::Result<Config, std::error_code> {
        if (error == std::errc::no_such_file_or_directory) {
          return ryx::ok(Config{});
        }
        return ryx::err(error);
      });
}

ryx::Result<void, std::error_code> save_config(const Config& config)
{
  std::ostringstream text;
  text << constants::config::model_key << "=" << config.model << "\n"
       << constants::config::language_key << "=" << config.language << "\n"
       << constants::config::pipe_to_key << "=" << config.pipe_to << "\n"
       << constants::config::prompt_key << "=" << config.prompt << "\n";
  return platform::replace_file(_path(), text.str());
}

} // namespace config

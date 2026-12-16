#ifndef ASRYX_CONFIG_CONFIG_HPP
#define ASRYX_CONFIG_CONFIG_HPP

#include "constants/constants.hpp"

#include <filesystem>
#include <ryx/result.hpp>
#include <string>
#include <system_error>

namespace config {

struct Config
{
  std::string model = std::string(constants::config::default_model);
  std::string language = std::string(constants::config::default_language);
  std::string pipe_to;
  std::string prompt;
};

// a missing file is a fresh install and reads as the defaults
ryx::Result<Config, std::error_code> load_config();
ryx::Result<void, std::error_code> save_config(const Config& config);
ryx::Result<Config, std::error_code> load_session(const std::filesystem::path& dir);
ryx::Result<void, std::error_code> save_session(const std::filesystem::path& dir,
                                                const Config& config);

} // namespace config

#endif // ASRYX_CONFIG_CONFIG_HPP

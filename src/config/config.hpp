#ifndef ASRYX_CONFIG_CONFIG_HPP
#define ASRYX_CONFIG_CONFIG_HPP

#include "constants/constants.hpp"

#include <filesystem>
#include <ryx/ryx.hpp>
#include <string>
#include <system_error>
#include <utility>

namespace config {

struct Config
{
  std::string model = std::string(constants::config::default_model);
  std::string language = std::string(constants::config::default_language);
  std::string pipe_to;
  std::string prompt;
};

ryx::Result<Config, std::error_code> load_config();
ryx::Result<void, std::error_code> save_config(const Config& config);
ryx::Result<Config, std::error_code> load_session(const std::filesystem::path& dir);
ryx::Result<void, std::error_code> save_session(const std::filesystem::path& dir,
                                                const Config& config);

template <class Load> auto read(Load load)
{
  return ryx::run<"ConfigUnreadable">(std::move(load)).template msg<"couldn't read the config">();
}

inline auto save(Config config)
{
  return ryx::run<"ConfigSaveFailed">([config = std::move(config)] {
           return save_config(config).transform([&config] { return config; });
         })
      .msg<"couldn't save the config">();
}

template <class Change> auto edit(Change change)
{
  return read(load_config).next([change = std::move(change)](Config& config) {
    change(config);
    return save(std::move(config));
  });
}

} // namespace config

#endif // ASRYX_CONFIG_CONFIG_HPP

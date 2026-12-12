#ifndef ASRYX_APP_SETTINGS_HPP
#define ASRYX_APP_SETTINGS_HPP

#include "config/config.hpp"
#include "engine/engine.hpp"
#include "model/model.hpp"

#include <filesystem>
#include <ryx/ryx.hpp>
#include <string>

namespace app {

// an empty value is refused, since --no-pipe and --no-prompt are how to clear one.
// fails with the flag that was given nothing
ryx::Result<void, std::string> non_empty(const std::string& flag, const std::string& value);

// a prompt is measured against the active model before it's saved
struct PromptPlan
{
  std::string prompt;
  config::Config config;
  std::filesystem::path model;
  int tokens = 0;
};

ryx::Result<PromptPlan, std::error_code> plan_prompt(const std::string& prompt);
// fails with the configured model's name
ryx::Result<PromptPlan, std::string> with_model(PromptPlan& plan);
ryx::Result<PromptPlan, std::error_code> measure(PromptPlan& plan);
// how long a refused prompt came out
struct PromptLength
{
  int tokens = 0;
};

std::string describe(const PromptLength& length);

ryx::Result<PromptPlan, PromptLength> prompt_fits(PromptPlan& plan);
ryx::Result<void, std::error_code> save_prompt(PromptPlan& plan);

inline auto set_pipe_to(std::string command)
{
  return ryx::run<"PipeEmpty">([command] { return non_empty("--pipe-to", command); })
      .msg<"--pipe-to needs a command, use --no-pipe to clear it">()
      .next<"ConfigUnreadable">(config::load_config)
      .msg<"couldn't read the config">()
      .next<"ConfigSaveFailed">([command](config::Config& cfg) {
        cfg.pipe_to = command;
        return config::save_config(cfg);
      })
      .msg<"couldn't save the config">();
}

inline auto set_prompt(std::string prompt)
{
  return ryx::run<"PromptEmpty">([prompt] { return non_empty("--prompt", prompt); })
      .msg<"--prompt needs text, use --no-prompt to clear it">()
      .next<"ConfigUnreadable">([prompt] { return plan_prompt(prompt); })
      .msg<"couldn't read the config">()
      .next<"ModelNotInstalled">(with_model)
      .msg<"the prompt is measured with the active model, which isn't installed">()
      .next<"ModelUnloadable">(measure)
      .msg<"couldn't load the active model to measure the prompt">()
      .next<"PromptTooLong">(prompt_fits)
      .msg<"the prompt is longer than whisper's 224 token limit">()
      .next<"ConfigSaveFailed">(save_prompt)
      .msg<"couldn't save the config">();
}

inline auto clear_pipe_to()
{
  return ryx::run<"ConfigUnreadable">(config::load_config)
      .msg<"couldn't read the config">()
      .next<"ConfigSaveFailed">([](config::Config& cfg) {
        cfg.pipe_to.clear();
        return config::save_config(cfg);
      })
      .msg<"couldn't save the config">();
}

inline auto clear_prompt()
{
  return ryx::run<"ConfigUnreadable">(config::load_config)
      .msg<"couldn't read the config">()
      .next<"ConfigSaveFailed">([](config::Config& cfg) {
        cfg.prompt.clear();
        return config::save_config(cfg);
      })
      .msg<"couldn't save the config">();
}

} // namespace app

#endif // ASRYX_APP_SETTINGS_HPP

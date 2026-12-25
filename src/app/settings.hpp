#ifndef ASRYX_APP_SETTINGS_HPP
#define ASRYX_APP_SETTINGS_HPP

#include "config/config.hpp"
#include "engine/engine.hpp"
#include "model/model.hpp"

#include <filesystem>
#include <ryx/ryx.hpp>
#include <string>
#include <system_error>
#include <utility>

namespace app {

struct PromptPlan
{
  config::Config config;
  std::filesystem::path model;
  int tokens = 0;
};

struct PromptLength
{
  int tokens = 0;
};

inline std::string describe(const PromptLength& length)
{
  return std::to_string(length.tokens) + " tokens";
}

inline ryx::Result<void, std::string> non_empty(const std::string& flag, const std::string& value)
{
  if (value.empty()) {
    return ryx::err(flag);
  }
  return ryx::ok();
}

inline auto set_pipe_to(const std::string& command)
{
  return ryx::run<"PipeEmpty">([command] { return non_empty("--pipe-to", command); })
      .msg<"--pipe-to needs a command, use --no-pipe to clear it">()
      .next([command] {
        return config::edit([command](config::Config& cfg) { cfg.pipe_to = command; });
      });
}

inline auto set_prompt(const std::string& prompt)
{
  return ryx::run<"PromptEmpty">([prompt] { return non_empty("--prompt", prompt); })
      .msg<"--prompt needs text, use --no-prompt to clear it">()
      .next([] { return config::read(config::load_config); })
      .next<"ModelNotInstalled">([prompt](config::Config& cfg) {
        cfg.prompt = prompt;
        return model::installed_model(cfg.model).transform([&cfg](std::filesystem::path path) {
          return PromptPlan{.config = std::move(cfg), .model = std::move(path)};
        });
      })
      .msg<"the prompt is measured with the active model, which isn't installed">()
      .next<"ModelUnloadable">([](PromptPlan& plan) {
        return engine::prompt_tokens(plan.model.string(), plan.config.prompt)
            .transform([&plan](int tokens) {
              plan.tokens = tokens;
              return std::move(plan);
            });
      })
      .msg<"couldn't load the active model to measure the prompt">()
      .next<"PromptTooLong">([](PromptPlan& plan) -> ryx::Result<PromptPlan, PromptLength> {
        if (plan.tokens > engine::MAX_PROMPT_TOKENS) {
          return ryx::err(PromptLength{.tokens = plan.tokens});
        }
        return ryx::ok(std::move(plan));
      })
      .msg<"the prompt is longer than whisper's 224 token limit">()
      .next([](PromptPlan& plan) { return config::save(std::move(plan.config)); });
}

inline auto clear_pipe_to()
{
  return config::edit([](config::Config& cfg) { cfg.pipe_to.clear(); });
}

inline auto clear_prompt()
{
  return config::edit([](config::Config& cfg) { cfg.prompt.clear(); });
}

} // namespace app

#endif // ASRYX_APP_SETTINGS_HPP

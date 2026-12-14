#include "app/settings.hpp"

#include "engine/engine.hpp"
#include "model/model.hpp"

#include <utility>

namespace app {

ryx::Result<void, std::string> non_empty(const std::string& flag, const std::string& value)
{
  if (value.empty()) {
    return ryx::err(flag);
  }
  return ryx::ok();
}

ryx::Result<PromptPlan, std::error_code> plan_prompt(const std::string& prompt)
{
  return config::load_config().transform([&prompt](config::Config cfg) {
    return PromptPlan{.prompt = prompt, .config = std::move(cfg), .model = {}, .tokens = 0};
  });
}

ryx::Result<PromptPlan, std::string> with_model(PromptPlan& plan)
{
  return model::installed_model(plan.config.model).transform([&plan](std::filesystem::path path) {
    plan.model = std::move(path);
    return std::move(plan);
  });
}

ryx::Result<PromptPlan, std::error_code> measure(PromptPlan& plan)
{
  return engine::prompt_tokens(plan.model.string(), plan.prompt).transform([&plan](int tokens) {
    plan.tokens = tokens;
    return std::move(plan);
  });
}

std::string describe(const PromptLength& length)
{
  return std::to_string(length.tokens) + " tokens";
}

ryx::Result<PromptPlan, PromptLength> prompt_fits(PromptPlan& plan)
{
  if (plan.tokens > engine::MAX_PROMPT_TOKENS) {
    return ryx::err(PromptLength{.tokens = plan.tokens});
  }
  return ryx::ok(std::move(plan));
}

ryx::Result<void, std::error_code> save_prompt(PromptPlan& plan)
{
  plan.config.prompt = plan.prompt;
  return config::save_config(plan.config);
}

} // namespace app

#include "model/commands.hpp"
#include "model/quantization/artifact.hpp"
#include "model/store.hpp"
#include "platform/fs.hpp"
#include "platform/result.hpp"

#include <filesystem>
#include <iostream>
#include <system_error>

namespace model {

namespace {

void _discard_staged(const QuantizePlan& plan)
{
  (void)platform::safe_delete_file(plan.staged);
}

} // namespace

ryx::Result<QuantizePlan, std::filesystem::path> plan_quantize(QuantizePlan plan)
{
  const auto name = artifact::quantized_model_name({.family = plan.name, .quant = plan.quant});
  plan.target = get_model_path(name);
  plan.staged = plan.target.parent_path() / ("." + plan.target.filename().string() + ".tmp");
  plan.quantizer = store::whisper_model_quantizer();
  plan.installed = is_model_installed(name);
  if (!plan.installed && !store::file_exists_nonempty(plan.quantizer)) {
    return ryx::err(plan.quantizer);
  }

  return ryx::ok(std::move(plan));
}

ryx::Result<QuantizePlan, std::error_code> run_quantizer(QuantizePlan& plan)
{
  if (plan.installed) {
    return ryx::ok(std::move(plan));
  }

  return platform::create_directories(plan.target.parent_path())
      .and_then([&plan] {
        _discard_staged(plan);
        std::cout << "Quantizing model " << plan.name << " as " << plan.quant << "...\n";
        return platform::run_process_blocking(
            {plan.quantizer.string(), plan.source.string(), plan.staged.string(), plan.quant});
      })
      .transform([&plan](platform::ExitStatus status) {
        plan.run = status;
        if (!platform::succeeded(status)) {
          _discard_staged(plan);
        }
        return std::move(plan);
      });
}

ryx::Result<QuantizePlan, std::error_code> store_quantized(QuantizePlan& plan)
{
  if (plan.installed) {
    return ryx::ok(std::move(plan));
  }

  return platform::checked([&plan](std::error_code& error) {
           std::filesystem::rename(plan.staged, plan.target, error);
         })
      .transform([&plan] { return std::move(plan); })
      .or_else([&plan](std::error_code error) -> ryx::Result<QuantizePlan, std::error_code> {
        _discard_staged(plan);
        return ryx::err(error);
      });
}

} // namespace model

#ifndef ASRYX_MODEL_COMMANDS_HPP
#define ASRYX_MODEL_COMMANDS_HPP

#include "config/config.hpp"
#include "model/model.hpp"
#include "model/quantization/artifact.hpp"
#include "model/store.hpp"
#include "platform/fs.hpp"
#include "platform/process.hpp"

#include <filesystem>
#include <ryx/ryx.hpp>
#include <string>
#include <system_error>
#include <utility>

namespace model {

struct InstallPlan
{
  std::string name;
  std::filesystem::path target;
  std::filesystem::path source;
  bool installed = false;
  bool cached = false;
  platform::ExitStatus download{};
};

struct QuantizePlan
{
  std::string name;
  std::string quant;
  std::filesystem::path source;
  std::filesystem::path target{};
  std::filesystem::path staged{};
  std::filesystem::path quantizer{};
  bool installed = false;
  platform::ExitStatus run{};
};

ryx::Result<InstallPlan, std::filesystem::path> plan_install(const std::string& name);
ryx::Result<InstallPlan, std::error_code> download_model(InstallPlan& plan);
ryx::Result<QuantizePlan, std::filesystem::path> plan_quantize(QuantizePlan plan);
ryx::Result<QuantizePlan, std::error_code> run_quantizer(QuantizePlan& plan);
ryx::Result<QuantizePlan, std::error_code> store_quantized(QuantizePlan& plan);

inline auto install_model(const std::string& name)
{
  return require_supported(name, artifact::is_supported_full_model)
      .next<"WhisperCheckoutMissing">([name] { return plan_install(name); })
      .msg<"the whisper.cpp checkout is incomplete, run ./package/install first">()
      .next<"ModelDownloadFailed">(download_model)
      .msg<"couldn't run the model downloader">()
      .next<"ModelDownloadRejected">([](InstallPlan& plan) {
        return platform::succeeded(plan.download).transform([&plan] { return std::move(plan); });
      })
      .msg<"the model download failed">()
      .next<"ModelDownloadIncomplete">(
          [](InstallPlan& plan) -> ryx::Result<InstallPlan, std::filesystem::path> {
            if (!plan.installed && !is_complete_model(plan.source, plan.name)) {
              return ryx::err(plan.source);
            }
            return ryx::ok(std::move(plan));
          })
      .msg<"the downloaded model is incomplete, run the install again">()
      .next<"ModelStoreFailed">([](InstallPlan& plan) -> ryx::Result<InstallPlan, std::error_code> {
        if (plan.installed) {
          return ryx::ok(std::move(plan));
        }
        return store::copy_model_into_store(plan.source, plan.target).transform([&plan] {
          return std::move(plan);
        });
      })
      .msg<"couldn't store the model">();
}

inline auto quantize_model(const std::string& name, const std::string& quant)
{
  return require_supported(name, artifact::is_supported_full_model)
      .next<"QuantUnsupported">([quant]() -> ryx::Result<void, std::string> {
        if (!artifact::is_supported_quant_type(quant)) {
          return ryx::err(quant);
        }
        return ryx::ok();
      })
      .msg<"unsupported quant type, use q4_0 q4_1 q5_0 q5_1 q8_0 q2_k q3_k q4_k q5_k q6_k">()
      .next([name] { return require_installed(name); })
      .next<"QuantizerMissing">([name, quant](std::filesystem::path& source) {
        return plan_quantize({.name = name, .quant = quant, .source = std::move(source)});
      })
      .msg<"the whisper.cpp quantizer is missing, run the installer first">()
      .next<"QuantizeFailed">(run_quantizer)
      .msg<"couldn't run the quantizer">()
      .next<"QuantizeRejected">([](QuantizePlan& plan) {
        return platform::succeeded(plan.run).transform([&plan] { return std::move(plan); });
      })
      .msg<"the quantizer failed">()
      .next<"ModelStoreFailed">(store_quantized)
      .msg<"couldn't store the quantized model">();
}

inline auto use_model(std::string name)
{
  return config::read(config::load_config)
      .next([name = std::move(name)](config::Config& cfg) {
        cfg.model = name;
        return validate_config(std::move(cfg));
      })
      .next([](const config::Config& cfg) {
        return require_installed(cfg.model).next(
            [cfg](const std::filesystem::path&) { return config::save(cfg); });
      });
}

inline auto use_language(std::string language)
{
  return config::read(config::load_config)
      .next([language = std::move(language)](config::Config& cfg) {
        cfg.language = language;
        return validate_config(std::move(cfg));
      })
      .next(config::save);
}

inline auto uninstall_model(const std::string& name)
{
  return require_supported(name, artifact::is_supported_model_artifact)
      .next([] { return config::read(config::load_config); })
      .next<"ModelActive">([name](const config::Config& cfg) -> ryx::Result<void, std::string> {
        if (cfg.model == name && is_model_installed(name)) {
          return ryx::err(name);
        }
        return ryx::ok();
      })
      .msg<"can't uninstall the active model, switch first with asryx --model use">()
      .next<"ModelDeleteFailed">([name]() -> ryx::Result<bool, std::error_code> {
        const auto path = get_model_path(name);
        if (!store::file_exists_nonempty(path)) {
          return ryx::ok(false);
        }
        return platform::safe_delete_file(path).transform([] { return true; });
      })
      .msg<"couldn't delete the model">();
}

} // namespace model

#endif // ASRYX_MODEL_COMMANDS_HPP

#ifndef ASRYX_MODEL_COMMANDS_HPP
#define ASRYX_MODEL_COMMANDS_HPP

#include "config/config.hpp"
#include "model/model.hpp"
#include "platform/process.hpp"

#include <filesystem>
#include <ryx/ryx.hpp>
#include <string>
#include <system_error>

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
  std::filesystem::path target;
  std::filesystem::path staged;
  std::filesystem::path quantizer;
  bool installed = false;
  platform::ExitStatus run{};
};

ryx::Result<InstallPlan, std::string> plan_install(const std::string& name);
// fails with the whisper.cpp path that's missing, and only when a download is needed
ryx::Result<InstallPlan, std::filesystem::path> require_downloader(InstallPlan& plan);
ryx::Result<InstallPlan, std::error_code> download_model(InstallPlan& plan);
ryx::Result<InstallPlan, platform::ExitStatus> downloaded(InstallPlan& plan);
ryx::Result<InstallPlan, std::error_code> store_model(InstallPlan& plan);

ryx::Result<void, std::string> supported_quant(const std::string& quant);
ryx::Result<QuantizePlan, std::filesystem::path> plan_quantize(QuantizePlan plan);
ryx::Result<QuantizePlan, std::error_code> run_quantizer(QuantizePlan& plan);
ryx::Result<QuantizePlan, platform::ExitStatus> quantized(QuantizePlan& plan);
ryx::Result<QuantizePlan, std::error_code> store_quantized(QuantizePlan& plan);

// fails with the model name when it's the active model and still installed
ryx::Result<void, std::string> inactive_model(const config::Config& cfg, const std::string& name);
// true when a file was removed, false when the model wasn't installed
ryx::Result<bool, std::error_code> delete_model(const std::string& name);

inline auto install_model(std::string name)
{
  return ryx::run<"ModelUnsupported">([name = std::move(name)] { return plan_install(name); })
      .msg<"unsupported model, see asryx --model list">()
      .next<"WhisperCheckoutMissing">(require_downloader)
      .msg<"the whisper.cpp checkout is incomplete, run ./package/install first">()
      .next<"ModelDownloadFailed">(download_model)
      .msg<"couldn't run the model downloader">()
      .next<"ModelDownloadRejected">(downloaded)
      .msg<"the model download failed">()
      .next<"ModelStoreFailed">(store_model)
      .msg<"couldn't store the model">();
}

inline auto quantize_model(const std::string& name, const std::string& quant)
{
  return ryx::run<"ModelUnsupported">([name] { return supported_full_model(name); })
      .msg<"unsupported model, see asryx --model list">()
      .next<"QuantUnsupported">([quant] { return supported_quant(quant); })
      .msg<"unsupported quant type, use q4_0 q4_1 q5_0 q5_1 q8_0 q2_k q3_k q4_k q5_k q6_k">()
      .next<"ModelNotInstalled">([name] { return installed_model(name); })
      .msg<"the model isn't installed, install it with asryx --model install">()
      .next<"QuantizerMissing">([name, quant](std::filesystem::path& source) {
        return plan_quantize({.name = name,
                              .quant = quant,
                              .source = std::move(source),
                              .target = {},
                              .staged = {},
                              .quantizer = {},
                              .installed = false,
                              .run = {}});
      })
      .msg<"the whisper.cpp quantizer is missing, run the installer first">()
      .next<"QuantizeFailed">(run_quantizer)
      .msg<"couldn't run the quantizer">()
      .next<"QuantizeRejected">(quantized)
      .msg<"the quantizer failed">()
      .next<"ModelStoreFailed">(store_quantized)
      .msg<"couldn't store the quantized model">();
}

inline auto use_model(std::string name)
{
  return ryx::run<"ConfigUnreadable">(config::load_config)
      .msg<"couldn't read the config">()
      .next([name = std::move(name)](config::Config& cfg) {
        cfg.model = name;
        return validate_config(std::move(cfg));
      })
      .next<"ModelNotInstalled">([](config::Config& cfg) {
        return installed_model(cfg.model).transform([&cfg](const auto&) { return std::move(cfg); });
      })
      .msg<"the model isn't installed, install it with asryx --model install">()
      .next<"ConfigSaveFailed">([](config::Config& cfg) {
        return config::save_config(cfg).transform([&cfg] { return cfg; });
      })
      .msg<"couldn't save the config">();
}

inline auto use_language(std::string language)
{
  return ryx::run<"ConfigUnreadable">(config::load_config)
      .msg<"couldn't read the config">()
      .next([language = std::move(language)](config::Config& cfg) {
        cfg.language = language;
        return validate_config(std::move(cfg));
      })
      .next<"ConfigSaveFailed">([](config::Config& cfg) {
        return config::save_config(cfg).transform([&cfg] { return cfg; });
      })
      .msg<"couldn't save the config">();
}

inline auto uninstall_model(const std::string& name)
{
  return ryx::run<"ModelUnsupported">([name] { return supported_model(name); })
      .msg<"unsupported model, see asryx --model list">()
      .next<"ConfigUnreadable">(config::load_config)
      .msg<"couldn't read the config">()
      .next<"ModelActive">([name](const config::Config& cfg) { return inactive_model(cfg, name); })
      .msg<"can't uninstall the active model, switch first with asryx --model use">()
      .next<"ModelDeleteFailed">([name] { return delete_model(name); })
      .msg<"couldn't delete the model">();
}

} // namespace model

#endif // ASRYX_MODEL_COMMANDS_HPP

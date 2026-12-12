#ifndef ASRYX_MODEL_MODEL_HPP
#define ASRYX_MODEL_MODEL_HPP

#include "config/config.hpp"

#include <filesystem>
#include <ryx/ryx.hpp>
#include <string>
#include <system_error>
#include <vector>

namespace model {

const std::vector<std::string>& get_supported_models();
const std::vector<std::string>& get_supported_quant_types();
const std::vector<std::string>& get_supported_languages();
std::filesystem::path get_model_path(const std::string& name);
std::filesystem::path get_vad_model_path();
bool is_model_installed(const std::string& name);
bool is_vad_model_installed();
bool is_supported_language(const std::string& language);
bool is_english_only_model(const std::string& name);

// each check fails with the value it rejected
ryx::Result<void, std::string> supported_model(const std::string& name);
ryx::Result<void, std::string> supported_full_model(const std::string& name);
ryx::Result<void, std::string> supported_language(const std::string& language);
ryx::Result<config::Config, std::string> language_fits(config::Config cfg);
ryx::Result<std::filesystem::path, std::string> installed_model(const std::string& name);
ryx::Result<std::filesystem::path, std::filesystem::path> installed_vad_model();
// only meaningful for a config that passed validate_config
std::string transcription_language(const config::Config& cfg);
ryx::Result<void, std::error_code> list_models();

inline auto validate_config(config::Config cfg)
{
  return ryx::run<"ModelUnsupported">([model = cfg.model] { return supported_model(model); })
      .msg<"unsupported model, see asryx --model list">()
      .next<"LanguageUnsupported">(
          [language = cfg.language] { return supported_language(language); })
      .msg<"unsupported language">()
      .next<"LanguageNeedsMultilingual">([cfg = std::move(cfg)] { return language_fits(cfg); })
      .msg<"the model is English-only, pick a multilingual one for this language">();
}

} // namespace model

#endif // ASRYX_MODEL_MODEL_HPP

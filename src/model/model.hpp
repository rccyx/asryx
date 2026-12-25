#ifndef ASRYX_MODEL_MODEL_HPP
#define ASRYX_MODEL_MODEL_HPP

#include "config/config.hpp"
#include "constants/constants.hpp"
#include "model/quantization/artifact.hpp"

#include <cstdint>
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
std::uintmax_t full_model_bytes(const std::string& name);
// an interrupted download leaves a file that exists but can't load
// super annoying bug, we need to verify first
bool is_complete_model(const std::filesystem::path& path, const std::string& name);
std::filesystem::path get_vad_model_path();
bool is_model_installed(const std::string& name);
bool is_vad_model_installed();
bool is_supported_language(const std::string& language);
bool is_english_only_model(const std::string& name);

ryx::Result<std::filesystem::path, std::string> installed_model(const std::string& name);
ryx::Result<std::filesystem::path, std::filesystem::path> installed_vad_model();
std::string transcription_language(const config::Config& cfg);
ryx::Result<void, std::error_code> list_models();

inline auto require_supported(const std::string& name, bool (*supported)(const std::string&))
{
  return ryx::run<"ModelUnsupported">([name, supported]() -> ryx::Result<void, std::string> {
           if (!supported(name)) {
             return ryx::err(name);
           }
           return ryx::ok();
         })
      .msg<"unsupported model, see asryx --model list">();
}

inline auto require_installed(const std::string& name)
{
  return ryx::run<"ModelNotInstalled">([name] { return installed_model(name); })
      .msg<"the model isn't installed, install it with asryx --model install">();
}

inline auto validate_config(config::Config cfg)
{
  return require_supported(cfg.model, artifact::is_supported_model_artifact)
      .next<"LanguageUnsupported">([language = cfg.language]() -> ryx::Result<void, std::string> {
        if (!is_supported_language(language)) {
          return ryx::err(language);
        }
        return ryx::ok();
      })
      .msg<"unsupported language">()
      .next<"LanguageNeedsMultilingual">([cfg = std::move(
                                              cfg)]() -> ryx::Result<config::Config, std::string> {
        if (is_english_only_model(cfg.model) && cfg.language != constants::config::auto_language &&
            cfg.language != constants::config::english_language)
        {
          return ryx::err(cfg.language);
        }
        return ryx::ok(cfg);
      })
      .msg<"the model is English-only, pick a multilingual one for this language">();
}

} // namespace model

#endif // ASRYX_MODEL_MODEL_HPP

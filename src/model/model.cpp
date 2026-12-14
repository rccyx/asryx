#include "model/model.hpp"

#include "config/config.hpp"
#include "constants/constants.hpp"
#include "model/quantization/artifact.hpp"
#include "model/store.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace model {

namespace {

ryx::Result<std::vector<std::string>, std::error_code> _installed_quantized_model_names()
{
  std::vector<std::string> names;
  std::error_code error;
  std::filesystem::directory_iterator entries(store::model_dir(), error);
  if (error == std::errc::no_such_file_or_directory) {
    return ryx::ok(names);
  }

  for (; !error && entries != std::filesystem::directory_iterator{}; entries.increment(error)) {
    const std::string filename = entries->path().filename().string();
    if (!entries->is_regular_file() || !filename.starts_with("ggml-") ||
        !filename.ends_with(".bin"))
    {
      continue;
    }

    const std::string name = filename.substr(5, filename.size() - 9);
    if (artifact::parse_quantized_model(name)) {
      names.push_back(name);
    }
  }

  if (error) {
    return ryx::err(error);
  }

  std::sort(names.begin(), names.end());
  return ryx::ok(std::move(names));
}

void _print_model(const std::string& name, bool installed, const std::string& active)
{
  const bool selected = name == active;
  std::cout << "  " << (selected ? "* " : "  ") << name << (installed ? " (installed)" : "")
            << (selected ? " (active)" : "") << "\n";
}

} // namespace

std::filesystem::path get_model_path(const std::string& name)
{
  return store::model_dir() / ("ggml-" + name + ".bin");
}

std::filesystem::path get_vad_model_path()
{
  return store::vad_model_path();
}

bool is_model_installed(const std::string& name)
{
  return store::file_exists_nonempty(get_model_path(name));
}

bool is_vad_model_installed()
{
  return store::file_exists_nonempty(store::vad_model_path());
}

bool is_supported_language(const std::string& language)
{
  if (language == constants::config::auto_language) {
    return true;
  }

  const auto& supported_languages = get_supported_languages();
  return std::find(supported_languages.begin(), supported_languages.end(), language) !=
         supported_languages.end();
}

bool is_english_only_model(const std::string& name)
{
  return artifact::is_english_only_artifact(name);
}

ryx::Result<void, std::string> supported_model(const std::string& name)
{
  if (!artifact::is_supported_model_artifact(name)) {
    return ryx::err(name);
  }

  return ryx::ok();
}

ryx::Result<void, std::string> supported_full_model(const std::string& name)
{
  if (!artifact::is_supported_full_model(name)) {
    return ryx::err(name);
  }

  return ryx::ok();
}

ryx::Result<void, std::string> supported_language(const std::string& language)
{
  if (!is_supported_language(language)) {
    return ryx::err(language);
  }

  return ryx::ok();
}

ryx::Result<config::Config, std::string> language_fits(config::Config cfg)
{
  if (is_english_only_model(cfg.model) && cfg.language != constants::config::auto_language &&
      cfg.language != constants::config::english_language)
  {
    return ryx::err(std::move(cfg.language));
  }

  return ryx::ok(std::move(cfg));
}

ryx::Result<std::filesystem::path, std::string> installed_model(const std::string& name)
{
  auto path = get_model_path(name);
  if (!store::file_exists_nonempty(path)) {
    return ryx::err(name);
  }

  return ryx::ok(std::move(path));
}

ryx::Result<std::filesystem::path, std::filesystem::path> installed_vad_model()
{
  auto path = store::vad_model_path();
  if (!store::file_exists_nonempty(path)) {
    return ryx::err(std::move(path));
  }

  return ryx::ok(std::move(path));
}

std::string transcription_language(const config::Config& cfg)
{
  if (is_english_only_model(cfg.model)) {
    return std::string(constants::config::english_language);
  }

  if (cfg.language == constants::config::auto_language) {
    return "";
  }

  return cfg.language;
}

namespace {
void _print_models(const config::Config& cfg, const std::vector<std::string>& quantized_models)
{
  std::cout << "Available models:\n";
  for (const auto& model_name : get_supported_models()) {
    _print_model(model_name, is_model_installed(model_name), cfg.model);
  }

  for (const auto& model_name : quantized_models) {
    _print_model(model_name, true, cfg.model);
  }

  std::cout << "\nVAD model:\n"
            << "  " << constants::paths::VAD_MODEL_FILE
            << (is_vad_model_installed() ? " (installed)" : " (missing)") << "\n";
}
} // namespace

ryx::Result<void, std::error_code> list_models()
{
  return config::load_config().and_then([](const config::Config& cfg) {
    return _installed_quantized_model_names().transform(
        [&cfg](const auto& quantized_models) { _print_models(cfg, quantized_models); });
  });
}

} // namespace model

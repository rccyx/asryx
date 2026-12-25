#include "config/config.hpp"
#include "constants/constants.hpp"
#include "model/commands.hpp"
#include "model/model.hpp"
#include "model/store.hpp"
#include "platform/fs.hpp"
#include "tests/model_store.hpp"
#include "tests/tests.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <libassert/assert.hpp>
#include <sstream>
#include <string>
#include <variant>

namespace {

std::filesystem::path _model_path(const std::string& name)
{
  return model::get_model_path(name);
}

std::filesystem::path _model_tmp_path(const std::string& name)
{
  const auto path = _model_path(name);
  return path.parent_path() / ("." + path.filename().string() + ".tmp");
}

std::filesystem::path _quantizer_marker_path()
{
  return model::store::model_dir() / ".quantizer.marker";
}

void _delete_if_exists(const std::filesystem::path& path)
{
  ASSERT(platform::safe_delete_file(path).has_value());
}

void _write_quantizer(bool succeeds)
{
  const auto path = model::store::whisper_model_quantizer();
  std::filesystem::create_directories(path.parent_path());
  std::ofstream file(path);
  file << "#!/bin/sh\n"
       << R"(printf '%s %s %s\n' "$1" "$2" "$3" > ')" << _quantizer_marker_path().string() << "'\n";

  if (succeeds) {
    file << "cp \"$1\" \"$2\"\nexit 0\n";
  }
  else {
    file << "exit 17\n";
  }

  file.close();
  std::filesystem::permissions(path, std::filesystem::perms::owner_exec,
                               std::filesystem::perm_options::add);
}

config::Config _config()
{
  auto loaded = config::load_config();
  ASSERT(loaded.has_value());
  return *loaded;
}

std::string _captured_model_list()
{
  std::ostringstream output;
  auto* const old_buffer = std::cout.rdbuf(output.rdbuf());
  const auto listed = model::list_models();
  std::cout.rdbuf(old_buffer);
  ASSERT(listed.has_value());
  return output.str();
}

void _assert_contains(const std::string& text, const std::string& needle)
{
  ASSERT(text.find(needle) != std::string::npos);
}

void _test_model_catalog()
{
  const auto& supported = model::get_supported_models();
  ASSERT(!supported.empty());
  ASSERT(std::find(supported.begin(), supported.end(),
                   std::string(constants::config::default_model)) != supported.end());

  const auto& languages = model::get_supported_languages();
  ASSERT(std::find(languages.begin(), languages.end(), std::string("fr")) != languages.end());
  ASSERT(std::find(languages.begin(), languages.end(), std::string("ar")) != languages.end());
  ASSERT(std::find(languages.begin(), languages.end(), std::string("yue")) != languages.end());
  ASSERT(model::is_supported_language(std::string(constants::config::auto_language)));
  ASSERT(!model::is_supported_language("jrnfejfef"));

  const auto& quant_types = model::get_supported_quant_types();
  ASSERT(std::find(quant_types.begin(), quant_types.end(), std::string("q5_0")) !=
         quant_types.end());
  ASSERT(std::find(quant_types.begin(), quant_types.end(), std::string("q6_k")) !=
         quant_types.end());
  ASSERT(std::find(quant_types.begin(), quant_types.end(), std::string("8")) == quant_types.end());
}

std::filesystem::path _test_missing_default_model()
{
  const auto path = model::get_model_path(std::string(constants::config::default_model));
  ASSERT(!path.empty());
  ASSERT(!model::get_vad_model_path().empty());
  ASSERT(!model::is_vad_model_installed());

  const auto missing_vad = model::installed_vad_model();
  ASSERT(!missing_vad.has_value());
  ASSERT(missing_vad.error() == model::get_vad_model_path());

  ASSERT(!model::is_model_installed(std::string(constants::config::default_model)));
  ASSERT(tag_from(model::use_model(std::string(constants::config::default_model))) ==
         "ModelNotInstalled");
  return path;
}

void _test_language_selection()
{
  model_store::write_model(std::string(constants::config::default_model));
  ASSERT(tag_from(model::use_model(std::string(constants::config::default_model))).empty());
  ASSERT(tag_from(model::use_language(std::string(constants::config::english_language))).empty());

  auto cfg = _config();
  ASSERT(cfg.model == std::string(constants::config::default_model));
  ASSERT(cfg.language == std::string(constants::config::english_language));
  ASSERT(model::transcription_language(cfg) == constants::config::english_language);

  // the failure keeps the value it refused, and nothing is saved
  const auto invalid_language = outcome_of(model::use_language("jrnfejfef"));
  ASSERT(tag_of(invalid_language) == "LanguageUnsupported");
  ASSERT(_config().language == std::string(constants::config::english_language));

  ASSERT(tag_from(model::use_language("fr")) == "LanguageNeedsMultilingual");
  ASSERT(_config().language == std::string(constants::config::english_language));

  model_store::write_model("base");
  ASSERT(tag_from(model::use_model("base")).empty());
  ASSERT(tag_from(model::use_language("fr")).empty());

  cfg = _config();
  ASSERT(cfg.model == std::string("base"));
  ASSERT(cfg.language == std::string("fr"));
  ASSERT(model::transcription_language(cfg) == "fr");

  ASSERT(tag_from(model::use_model(std::string(constants::config::default_model))) ==
         "LanguageNeedsMultilingual");
  cfg = _config();
  ASSERT(cfg.model == std::string("base"));
  ASSERT(cfg.language == std::string("fr"));

  ASSERT(tag_from(model::use_language(std::string(constants::config::auto_language))).empty());
}

void _test_model_quantization()
{
  _delete_if_exists(model::store::whisper_model_quantizer());
  ASSERT(tag_from(model::quantize_model("base", "q5_0")) == "QuantizerMissing");
  ASSERT(!std::filesystem::exists(_model_path("base-q5_0")));

  ASSERT(tag_from(model::quantize_model("base", "banana")) == "QuantUnsupported");
  ASSERT(tag_from(model::quantize_model("base", "8")) == "QuantUnsupported");
  ASSERT(tag_from(model::quantize_model("small", "q5_0")) == "ModelNotInstalled");

  // a quantizer that exits nonzero is a rejection, and its staged output is discarded
  _write_quantizer(false);
  const auto failed_quantizer = outcome_of(model::quantize_model("base", "q5_0"));
  ASSERT(tag_of(failed_quantizer) == "QuantizeRejected");
  std::visit(
      [](const auto& failure) {
        if constexpr (requires { failure.cause.code; }) {
          ASSERT(failure.cause.code == 17);
        }
      },
      failed_quantizer.error());
  ASSERT(!std::filesystem::exists(_model_path("base-q5_0")));
  ASSERT(!std::filesystem::exists(_model_tmp_path("base-q5_0")));

  _delete_if_exists(_quantizer_marker_path());
  _write_quantizer(true);
  ASSERT(tag_from(model::quantize_model("base", "q5_0")).empty());
  ASSERT(std::filesystem::exists(_model_path("base-q5_0")));
  ASSERT(!std::filesystem::exists(_model_tmp_path("base-q5_0")));
  ASSERT(std::filesystem::exists(_quantizer_marker_path()));

  // an existing quantized model isn't rebuilt
  _delete_if_exists(_quantizer_marker_path());
  ASSERT(tag_from(model::quantize_model("base", "q5_0")).empty());
  ASSERT(!std::filesystem::exists(_quantizer_marker_path()));

  _assert_contains(_captured_model_list(), "base-q5_0 (installed)");

  ASSERT(tag_from(model::use_model("base-q5_0")).empty());
  ASSERT(tag_from(model::use_language("fr")).empty());

  model_store::write_model(std::string(constants::config::default_model));
  ASSERT(tag_from(model::quantize_model(std::string(constants::config::default_model), "q5_1"))
             .empty());
  ASSERT(tag_from(model::use_model(std::string(constants::config::default_model) + "-q5_1")) ==
         "LanguageNeedsMultilingual");
  ASSERT(model::transcription_language(_config()) == "fr");

  ASSERT(tag_from(model::use_language(std::string(constants::config::auto_language))).empty());
  ASSERT(tag_from(model::use_model(std::string(constants::config::default_model))).empty());
  ASSERT(tag_from(model::quantize_model("base", "q5_1")).empty());
  ASSERT(tag_from(model::use_model(std::string(constants::config::default_model))).empty());
}

void _write_downloader(std::uintmax_t bytes)
{
  const auto path = model::store::whisper_model_downloader();
  std::filesystem::create_directories(path.parent_path());
  std::filesystem::create_directories(model::store::whisper_source_dir() / ".git");
  // like the real one, it leaves a file that's already there alone
  std::ofstream(path) << "f=models/ggml-$1.bin\n[ -f \"$f\" ] || truncate -s " << bytes
                      << " \"$f\"\n";
}

void _test_truncated_models()
{
  const std::string name = "tiny.en";
  const auto bytes = model::full_model_bytes(name);
  const auto cached = model::store::whisper_model_path(name);

  _write_downloader(bytes / 2);
  ASSERT(tag_from(model::install_model(name)) == "ModelDownloadIncomplete");
  ASSERT(!std::filesystem::exists(_model_path(name)));

  // the cut short download is still cached here, and an old install is cut short too
  ASSERT(std::filesystem::file_size(cached) == bytes / 2);
  model_store::write_model(name);
  std::filesystem::resize_file(_model_path(name), bytes / 2);
  ASSERT(!model::is_model_installed(name));
  _write_downloader(bytes);
  ASSERT(tag_from(model::install_model(name)).empty());
  ASSERT(std::filesystem::file_size(_model_path(name)) == bytes);

  model_store::write_model(name + "-q4_0");
  ASSERT(!model::is_model_installed(name + "-q4_0"));
  _delete_if_exists(_model_path(name + "-q4_0"));
  _delete_if_exists(_model_path(name));
  _delete_if_exists(cached);
}

void _test_quantized_uninstall()
{
  const auto removed = outcome_of(model::uninstall_model("base-q5_0"));
  ASSERT(removed.has_value() && *removed);
  ASSERT(!std::filesystem::exists(_model_path("base-q5_0")));
  ASSERT(std::filesystem::exists(_model_path("base")));

  ASSERT(tag_from(model::uninstall_model("base")).empty());
  ASSERT(!std::filesystem::exists(_model_path("base")));
  ASSERT(std::filesystem::exists(_model_path("base-q5_1")));

  const auto absent = outcome_of(model::uninstall_model("base"));
  ASSERT(absent.has_value() && !*absent);
}

void _test_active_model_uninstall(const std::filesystem::path& path)
{
  ASSERT(tag_from(model::uninstall_model(std::string(constants::config::default_model))) ==
         "ModelActive");
  ASSERT(std::filesystem::exists(path));
  ASSERT(tag_from(model::uninstall_model("not-a-model")) == "ModelUnsupported");
}

} // namespace

void run_test_model()
{
  _test_model_catalog();
  const auto path = _test_missing_default_model();
  _test_language_selection();
  _test_model_quantization();
  _test_truncated_models();
  _test_quantized_uninstall();
  _test_active_model_uninstall(path);

  std::cout << "test_model passed\n";
}

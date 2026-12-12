#include "model/store.hpp"

#include "constants/constants.hpp"
#include "platform/fs.hpp"
#include "platform/result.hpp"

#include <filesystem>
#include <string>

namespace model::store {

namespace {

std::filesystem::path _build_whisper_model_quantizer()
{
#ifdef ASRYX_BUILD_DIR
  return std::filesystem::path(ASRYX_BUILD_DIR) / "bin/whisper-quantize";
#else
  return {};
#endif
}

} // namespace

std::filesystem::path model_dir()
{
  return platform::get_home_relative_path(std::string(constants::paths::models_dir_rel));
}

std::filesystem::path vad_model_path()
{
  return model_dir() / std::string(constants::paths::VAD_MODEL_FILE);
}

std::filesystem::path whisper_source_dir()
{
  return platform::get_home_relative_path(std::string(constants::paths::whisper_checkout_rel));
}

std::filesystem::path whisper_model_path(const std::string& name)
{
  return whisper_source_dir() / "models" / ("ggml-" + name + ".bin");
}

std::filesystem::path whisper_model_downloader()
{
  return whisper_source_dir() / "models/download-ggml-model.sh";
}

std::filesystem::path whisper_model_quantizer()
{
  std::filesystem::path installed = whisper_source_dir() / "build/bin/whisper-quantize";
  if (file_exists_nonempty(installed)) {
    return installed;
  }

  std::filesystem::path built = _build_whisper_model_quantizer();
  if (!built.empty() && file_exists_nonempty(built)) {
    return built;
  }

  return installed;
}

bool file_exists_nonempty(const std::filesystem::path& path)
{
  std::error_code error;
  return std::filesystem::is_regular_file(path, error) && !std::filesystem::is_empty(path, error);
}

ryx::Result<void, std::error_code> copy_model_into_store(const std::filesystem::path& source,
                                                         const std::filesystem::path& target)
{
  std::error_code error;
  std::filesystem::create_directories(target.parent_path(), error);
  if (error) {
    return ryx::err(error);
  }

  const auto tmp = target.parent_path() / ("." + target.filename().string() + ".tmp");
  return platform::checked([&](std::error_code& copied) {
           std::filesystem::copy_file(source, tmp,
                                      std::filesystem::copy_options::overwrite_existing, copied);
         })
      .and_then([&] {
        return platform::checked(
            [&](std::error_code& renamed) { std::filesystem::rename(tmp, target, renamed); });
      })
      .or_else([&tmp](std::error_code cause) -> ryx::Result<void, std::error_code> {
        // the copy failure is what the caller needs, a leftover temp file is harmless
        (void)platform::safe_delete_file(tmp);
        return ryx::err(cause);
      });
}

} // namespace model::store

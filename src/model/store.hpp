#ifndef ASRYX_MODEL_STORE_HPP
#define ASRYX_MODEL_STORE_HPP

#include <filesystem>
#include <ryx/result.hpp>
#include <string>
#include <system_error>

namespace model::store {

std::filesystem::path model_dir();
std::filesystem::path vad_model_path();
std::filesystem::path whisper_source_dir();
std::filesystem::path whisper_model_path(const std::string& name);
std::filesystem::path whisper_model_downloader();
std::filesystem::path whisper_model_quantizer();
bool file_exists_nonempty(const std::filesystem::path& path);
// a staged copy is renamed into place, so a failed copy never leaves a truncated model
ryx::Result<void, std::error_code> copy_model_into_store(const std::filesystem::path& source,
                                                         const std::filesystem::path& target);

} // namespace model::store

#endif // ASRYX_MODEL_STORE_HPP

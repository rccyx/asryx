#include "model/tools.hpp"

#include "model/model.hpp"
#include "model/quantization/artifact.hpp"
#include "model/store.hpp"

#include <filesystem>
#include <fstream>

namespace model_test {

namespace fs = std::filesystem;

void place_model(const std::string& name)
{
  const auto path = model::get_model_path(name);
  const auto quantized = model::artifact::parse_quantized_model(name);
  fs::create_directories(path.parent_path());
  std::ofstream(path) << "model";
  fs::resize_file(path, model::full_model_bytes(quantized ? quantized->family : name));
}

void place_quantizer(const std::string& script)
{
  const auto path = model::store::whisper_model_quantizer();
  fs::create_directories(path.parent_path());
  std::ofstream(path) << "#!/bin/sh\n" << script << '\n';
  fs::permissions(path, fs::perms::owner_exec, fs::perm_options::add);
}

void place_downloader(std::uintmax_t bytes)
{
  const auto path = model::store::whisper_model_downloader();
  fs::create_directories(path.parent_path());
  fs::create_directories(model::store::whisper_source_dir() / ".git");
  std::ofstream(path) << "f=models/ggml-$1.bin\n[ -f \"$f\" ] || truncate -s " << bytes
                      << " \"$f\"\n";
}

} // namespace model_test

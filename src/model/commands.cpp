#include "model/commands.hpp"

#include "model/store.hpp"
#include "platform/fs.hpp"

#include <iostream>

namespace model {

ryx::Result<InstallPlan, std::filesystem::path> plan_install(const std::string& name)
{
  InstallPlan plan{.name = name,
                   .target = get_model_path(name),
                   .source = store::whisper_model_path(name)};
  plan.installed = is_complete_model(plan.target, name);
  plan.cached = is_complete_model(plan.source, name);
  if (plan.installed || plan.cached) {
    return ryx::ok(std::move(plan));
  }

  const auto checkout = store::whisper_source_dir();
  if (!std::filesystem::exists(checkout / ".git")) {
    return ryx::err(checkout);
  }

  const auto downloader = store::whisper_model_downloader();
  if (!std::filesystem::exists(downloader)) {
    return ryx::err(downloader);
  }

  return ryx::ok(std::move(plan));
}

ryx::Result<InstallPlan, std::error_code> download_model(InstallPlan& plan)
{
  if (plan.installed) {
    return ryx::ok(std::move(plan));
  }

  if (plan.cached) {
    std::cout << "Using cached whisper.cpp model: " << plan.source << "\n";
    return ryx::ok(std::move(plan));
  }

  std::cout << "Downloading model " << plan.name << " via whisper.cpp downloader...\n";
  const std::string script = R"(cd "$1" && bash ./models/download-ggml-model.sh "$2")";
  // the downloader skips a file that exists, so a cut short one would never be replaced
  return platform::safe_delete_file(plan.source)
      .and_then([&] {
        return platform::run_process_blocking({"bash", "-c", script, "asryx-model-download",
                                               store::whisper_source_dir().string(), plan.name});
      })
      .transform([&plan](platform::ExitStatus status) {
        plan.download = status;
        return std::move(plan);
      });
}

} // namespace model

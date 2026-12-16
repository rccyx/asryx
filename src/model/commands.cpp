#include "model/commands.hpp"

#include "model/store.hpp"
#include "platform/fs.hpp"

#include <iostream>

namespace model {

ryx::Result<InstallPlan, std::string> plan_install(const std::string& name)
{
  return supported_full_model(name).transform([&name] {
    InstallPlan plan{.name = name,
                     .target = get_model_path(name),
                     .source = store::whisper_model_path(name)};
    plan.installed = store::file_exists_nonempty(plan.target);
    plan.cached = store::file_exists_nonempty(plan.source);
    return plan;
  });
}

ryx::Result<InstallPlan, std::filesystem::path> require_downloader(InstallPlan& plan)
{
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
  return platform::run_process_blocking({"bash", "-c", script, "asryx-model-download",
                                         store::whisper_source_dir().string(), plan.name})
      .transform([&plan](platform::ExitStatus status) {
        plan.download = status;
        return std::move(plan);
      });
}

ryx::Result<InstallPlan, platform::ExitStatus> downloaded(InstallPlan& plan)
{
  return platform::succeeded(plan.download).transform([&plan] { return std::move(plan); });
}

ryx::Result<InstallPlan, std::error_code> store_model(InstallPlan& plan)
{
  if (plan.installed) {
    return ryx::ok(std::move(plan));
  }

  return store::copy_model_into_store(plan.source, plan.target).transform([&plan] {
    return std::move(plan);
  });
}

ryx::Result<void, std::string> inactive_model(const config::Config& cfg, const std::string& name)
{
  if (cfg.model == name && is_model_installed(name)) {
    return ryx::err(name);
  }

  return ryx::ok();
}

ryx::Result<bool, std::error_code> delete_model(const std::string& name)
{
  const auto path = get_model_path(name);
  if (!store::file_exists_nonempty(path)) {
    return ryx::ok(false);
  }

  return platform::safe_delete_file(path).transform([] { return true; });
}

} // namespace model

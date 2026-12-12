#include "runtime/transcription/transcription.hpp"

#include "constants/constants.hpp"
#include "runtime/session/session.hpp"
#include "runtime/session/storage.hpp"

#include <filesystem>
#include <iostream>
#include <string>
#include <utility>

namespace runtime::transcription {

namespace {

using Path = std::filesystem::path;

// keeps the session for a later look and says where it went
ryx::Result<void, platform::FileFault> _keep(const Path& dir)
{
  return session::retain(dir)
      .transform([](const Path& kept) { std::cerr << "recording kept in " << kept << '\n'; })
      .transform_error(platform::at(dir));
}

ryx::Result<void, platform::FileFault> _discard(const Path& dir)
{
  return session::clean_payload(dir).transform_error(platform::at(dir));
}

ryx::Result<void, platform::FileFault> _log(const Path& dir, const std::string& content)
{
  return session::write_log(dir, content)
      .transform([](const Path&) {})
      .transform_error(platform::at(dir / std::string(constants::runtime::error_log_file)));
}

} // namespace

ryx::Result<Delivery, std::error_code> with_config(Delivery delivery)
{
  return config::load_config().transform([&delivery](config::Config cfg) {
    delivery.config = std::move(cfg);
    return std::move(delivery);
  });
}

ryx::Result<Delivery, std::string> with_clipboard(Delivery& delivery)
{
  return engine::clipboard_command().transform([&delivery](std::vector<std::string> command) {
    delivery.clipboard = std::move(command);
    return std::move(delivery);
  });
}

ryx::Result<Delivery, std::error_code> copy(Delivery& delivery)
{
  return engine::copy_to_clipboard(delivery.clipboard, delivery.output)
      .transform([&delivery](platform::ExitStatus status) {
        delivery.copied = status;
        return std::move(delivery);
      });
}

ryx::Result<Delivery, platform::ExitStatus> copied(Delivery& delivery)
{
  return platform::succeeded(delivery.copied).transform([&delivery] {
    return std::move(delivery);
  });
}

ryx::Result<Delivery, std::error_code> pipe(Delivery& delivery)
{
  // a partial transcript is for the user to check, never for a command to act on
  if (delivery.config.pipe_to.empty() || delivery.partial) {
    return ryx::ok(std::move(delivery));
  }
  return platform::run_process_with_stdin({"sh", "-c", delivery.config.pipe_to}, delivery.output)
      .transform([&delivery](platform::ExitStatus status) {
        delivery.pipe_failed = !platform::succeeded(status);
        return std::move(delivery);
      });
}

ryx::Result<void, platform::FileFault> conclude(Delivery& delivery)
{
  const auto& dir = delivery.dir;
  if (delivery.pipe_failed) {
    std::cerr << "pipe target failed (transcript was copied to clipboard)\n";
    engine::notify(constants::notifications::pipe_failed);
    return _log(dir, "warning: pipe target failed (transcript copied)\n").and_then([&dir] {
      return _keep(dir);
    });
  }
  if (delivery.partial) {
    engine::notify("partial transcription copied (recording retained)");
  }
  else {
    engine::notify(delivery.config.pipe_to.empty() ? constants::notifications::transcription_copied
                                                   : constants::notifications::pipe_copied);
  }
  return delivery.retain ? _keep(dir) : _discard(dir);
}

ryx::Result<void, std::error_code> mark_transcribing(const Path& dir)
{
  return session::write_state(dir, constants::runtime::transcribing_state);
}

ryx::Result<Batch, std::string> plan_batch(const Path& dir, const config::Config& cfg)
{
  return model::installed_model(cfg.model).transform([&](const Path& model_path) {
    return Batch{
        .dir = dir,
        .request = {.model_path = model_path.string(),
                    .vad_model_path = {},
                    .wav_path = session::recorder_wav_path(dir).string(),
                    .language = model::transcription_language(cfg),
                    .prompt = cfg.prompt,
                    .cancel_marker_path = session::cancel_marker_path(dir).string()}
    };
  });
}

ryx::Result<Batch, Path> plan_vad(Batch& batch)
{
  return model::installed_vad_model().transform([&batch](const Path& vad) {
    batch.request.vad_model_path = vad.string();
    return std::move(batch);
  });
}

ryx::Result<engine::Transcript, platform::FileFault> transcribe(const Batch& batch)
{
  return engine::transcribe(batch.request);
}

ryx::Result<std::optional<Delivery>, platform::FileFault> settle(const Path& dir,
                                                                 engine::Transcript& transcript)
{
  const auto nothing = [] {
    return std::optional<Delivery>{};
  };
  // a cancel that landed mid decode wins over whatever whisper produced
  if (session::cancel_requested(dir)) {
    engine::notify(constants::notifications::cancelled);
    return _discard(dir).transform(nothing);
  }
  auto output = session::trim(std::move(transcript.text));
  if (!transcript.reliable) {
    engine::notify("no reliable transcription (recording retained)");
    return _log(dir, "warning: transcript failed the reliability checks\n")
        .and_then([&dir] { return _keep(dir); })
        .transform(nothing);
  }
  if (output.empty()) {
    engine::notify("no output");
    return _discard(dir).transform(nothing);
  }
  const auto saved = dir / "transcript.txt";
  return platform::write_file(saved, output).transform_error(platform::at(saved)).transform([&] {
    return std::optional<Delivery>(Delivery{.dir = dir,
                                            .output = output,
                                            .retain = false,
                                            .partial = false,
                                            .config = {},
                                            .clipboard = {},
                                            .copied = {},
                                            .pipe_failed = false});
  });
}

} // namespace runtime::transcription

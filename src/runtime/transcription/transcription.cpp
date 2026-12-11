#include "runtime/transcription/transcription.hpp"

#include "config/config.hpp"
#include "constants/constants.hpp"
#include "engine/engine.hpp"
#include "model/model.hpp"
#include "platform/process.hpp"
#include "runtime/session/session.hpp"
#include "runtime/session/storage.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/types.h>
#include <utility>

namespace runtime::transcription {

namespace {

struct TranscriptionContext
{
  config::Config config;
  engine::TranscriptionRequest request;
};

yx::Result<void> _clean_cancelled(const std::filesystem::path& runtime_dir)
{
  return session::clean_payload(runtime_dir).transform([] {
    yx::ignore_failure(engine::send_notification(std::string(constants::notifications::cancelled)));
  });
}

yx::Result<TranscriptionContext> _build_context(const std::filesystem::path& runtime_dir,
                                                config::Config config)
{
  return model::transcription_language_for(config).and_then(
      [&runtime_dir, config = std::move(config)](const std::string& language) {
        return model::get_model_path(config.model)
            .and_then([&runtime_dir, config, language](const std::string& model_path) {
              return model::get_vad_model_path().transform(
                  [&runtime_dir, config, language, model_path](std::string vad_model_path) {
                    return TranscriptionContext{
                        .config = config,
                        .request = {.model_path = model_path,
                                    .vad_model_path = std::move(vad_model_path),
                                    .wav_path = session::recorder_wav_path(runtime_dir).string(),
                                    .language = language,
                                    .prompt = config.prompt,
                                    .cancel_marker_path =
                                        session::cancel_marker_path(runtime_dir).string()}
                    };
                  });
            });
      });
}

} // namespace

yx::Result<void> deliver(const DeliveryInput& input)
{
  const auto& [runtime_dir, config, output, retain, partial] = input;
  const auto cleanup = [&]() -> yx::Result<void> {
    if (!retain) {
      return session::clean_payload(runtime_dir);
    }
    return session::retain(runtime_dir).transform([](const std::filesystem::path& path) {
      std::cerr << "session retained: " << path << '\n';
    });
  };
  const auto copied = engine::copy_to_clipboard(output);
  if (!copied) {
    return std::unexpected(copied.error());
  }

  if (!*copied) {
    return yx::fail(yx::ErrorCode::clipboard, "clipboard copy failed (transcript was not copied)");
  }

  if (partial) {
    yx::ignore_failure(
        engine::send_notification("partial transcription copied (recording retained)"));
    return cleanup();
  }
  if (config.pipe_to.empty()) {
    yx::ignore_failure(
        engine::send_notification(std::string(constants::notifications::transcription_copied)));
    return cleanup();
  }

  const auto piped = platform::run_process_with_stdin({"sh", "-c", config.pipe_to}, output);
  if (!piped) {
    return std::unexpected(piped.error());
  }

  if (!*piped) {
    std::cerr << "pipe target failed (transcript was copied to clipboard)\n";
    YX_TRY(session::write_log(runtime_dir, "warning: pipe target failed (transcript copied)\n"));
    YX_TRY(saved, session::retain(runtime_dir));
    std::cerr << "session retained: " << saved << '\n';
    yx::ignore_failure(
        engine::send_notification(std::string(constants::notifications::pipe_failed)));
    return yx::ok();
  }

  yx::ignore_failure(engine::send_notification(std::string(constants::notifications::pipe_copied)));
  return cleanup();
}

yx::Result<void> stop_and_transcribe(const std::filesystem::path& runtime_dir, pid_t rec_pid)
{
  const auto stopped = engine::stop_recording(rec_pid);
  if (!stopped) {
    return std::unexpected(stopped.error());
  }

  if (!*stopped) {
    yx::ignore_failure(engine::send_notification("recorder didn't stop"));
    return yx::ok();
  }

  const auto state_written =
      session::write_state(runtime_dir, std::string(constants::runtime::transcribing_state));
  if (!state_written) {
    return std::unexpected(state_written.error());
  }

  return transcribe_stopped(runtime_dir);
}

yx::Result<void> transcribe_stopped(const std::filesystem::path& runtime_dir)
{
  const auto context = config::load_config().and_then([&runtime_dir](config::Config config) {
    return _build_context(runtime_dir, std::move(config));
  });
  if (!context) {
    return std::unexpected(context.error());
  }

  const auto transcription = engine::transcribe(context->request);
  if (!transcription) {
    if (session::cancel_requested(runtime_dir)) {
      return _clean_cancelled(runtime_dir);
    }

    return std::unexpected(transcription.error());
  }

  if (session::cancel_requested(runtime_dir)) {
    return _clean_cancelled(runtime_dir);
  }

  const auto output = session::trim(*transcription);
  if (output.empty()) {
    yx::ignore_failure(engine::send_notification("no output"));
    return session::clean_payload(runtime_dir);
  }

  std::ofstream saved(runtime_dir / "transcript.txt");
  if (!(saved << output) || !saved.flush()) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot save transcript");
  }
  saved.close();
  if (!saved) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot close transcript");
  }
  return deliver({.runtime_dir = runtime_dir, .config = context->config, .output = output});
}

} // namespace runtime::transcription

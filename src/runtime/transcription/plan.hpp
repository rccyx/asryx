#ifndef ASRYX_RUNTIME_TRANSCRIPTION_PLAN_HPP
#define ASRYX_RUNTIME_TRANSCRIPTION_PLAN_HPP

#include "config/config.hpp"
#include "engine/engine.hpp"
#include "model/model.hpp"
#include "runtime/session/session.hpp"

#include <filesystem>
#include <ryx/ryx.hpp>

namespace runtime::transcription {

struct Plan
{
  std::filesystem::path dir;
  engine::TranscriptionRequest request;
};

inline auto plan(const std::filesystem::path& dir, const config::Config& cfg)
{
  return model::require_installed(cfg.model)
      .next<"VadModelMissing">([dir, cfg](const std::filesystem::path& whisper) {
        return model::installed_vad_model().transform([&](const std::filesystem::path& vad) {
          return Plan{
              .dir = dir,
              .request = {.model_path = whisper.string(),
                          .vad_model_path = vad.string(),
                          .wav_path = session::recorder_wav_path(dir).string(),
                          .language = model::transcription_language(cfg),
                          .prompt = cfg.prompt,
                          .cancel_marker_path = session::cancel_marker_path(dir).string()}
          };
        });
      })
      .msg<"the VAD model is missing, run ./package/install first">();
}

} // namespace runtime::transcription

#endif // ASRYX_RUNTIME_TRANSCRIPTION_PLAN_HPP

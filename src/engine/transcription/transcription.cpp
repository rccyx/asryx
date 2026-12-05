#include "engine/transcription/transcription.hpp"

#include "engine/audio/audio.hpp"
#include "engine/transcription/request/request.hpp"
#include "engine/transcription/vad/speech.hpp"
#include "engine/transcription/whisper/api.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <utility>

namespace engine::transcription {

namespace {

constexpr int MAX_PROMPT_TOKENS = 224;

yx::Result<void> _validate_prompt_tokens(int tokens)
{
  if (tokens <= MAX_PROMPT_TOKENS) {
    return yx::ok();
  }

  return yx::fail(yx::ErrorCode::transcription, "prompt is " + std::to_string(tokens) +
                                                    " tokens, maximum is " +
                                                    std::to_string(MAX_PROMPT_TOKENS));
}

} // namespace

yx::Result<void> validate_prompt(const std::string& model_path, const std::string& prompt)
{
  auto ctx = whisper::load_context(model_path);
  if (!ctx) {
    return std::unexpected(ctx.error());
  }

  return whisper::prompt_token_count(*ctx, prompt).and_then([](int tokens) {
    return _validate_prompt_tokens(tokens);
  });
}

yx::Result<std::string> decode_buffer(whisper::Context& context, TranscriptionRequest& request,
                                      std::span<const float> samples, double speech_seconds)
{
  const auto primary_input = whisper::TranscribeInput{
      .ctx = &context,
      .request = &request,
      .samples = samples,
      .use_vad = true,
      .permissive_no_speech = false,
      .prompt_override = {},
  };

  if (!whisper::transcribe(primary_input)) {
    if (!request.cancel_marker_path.empty() && std::filesystem::exists(request.cancel_marker_path))
    {
      return yx::fail(yx::ErrorCode::cancelled, "transcription canceled");
    }

    return yx::fail(yx::ErrorCode::transcription, "transcription failed");
  }

  auto text = whisper::read_output(context);
  // sometimes you speak for 30s straight & then all you get is: "hey, hey"
  // someone speaking normally covers about 1 word every 8 seconds or so
  // and that's the absolute bare minimum.
  // So if the VAD detects 16s of actual speech and the word count is <= 2,
  // yeah, it's sus.
  // so run it again without VAD & allow non speech this time and get the text, if it's still sus,
  // well we tried, just send anyway
  if (vad::looks_suspicious(text, speech_seconds)) {
    const auto fallback_input = whisper::TranscribeInput{
        .ctx = &context,
        .request = &request,
        .samples = samples,
        .use_vad = false,
        .permissive_no_speech = true,
        .prompt_override = {},
    };

    if (whisper::transcribe(fallback_input)) {
      const auto fallback_text = whisper::read_output(context);
      if (vad::retry_is_better(text, fallback_text, speech_seconds)) {
        text = fallback_text;
      }
    }
  }

  return yx::ok(std::move(text));
}

yx::Result<std::string> run(const TranscriptionRequest& request)
{
  const auto valid_request = request::validate(request);
  if (!valid_request) {
    return std::unexpected(valid_request.error());
  }

  const auto samples = audio::read_pcm16_wav(request.wav_path);
  if (!samples) {
    return std::unexpected(samples.error());
  }

  auto ctx = whisper::load_context(request.model_path);
  if (!ctx) {
    return std::unexpected(ctx.error());
  }

  auto transcription_request = request;

  const double speech_seconds = whisper::detected_speech_seconds({
      .vad_model_path = request.vad_model_path,
      .samples = std::span<const float>(*samples),
  });
  return decode_buffer(*ctx, transcription_request, *samples, speech_seconds);
}

} // namespace engine::transcription

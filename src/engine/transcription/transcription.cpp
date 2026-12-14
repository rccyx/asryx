#include "engine/transcription/transcription.hpp"

#include "engine/audio/audio.hpp"
#include "engine/transcription/vad/speech.hpp"
#include "engine/transcription/whisper/api.hpp"

#include <iostream>
#include <span>
#include <string>
#include <utility>

namespace engine::transcription {

ryx::Result<int, std::error_code> prompt_tokens(const std::string& model_path,
                                                const std::string& prompt)
{
  return whisper::load_context(model_path).transform([&prompt](const whisper::Context& context) {
    return whisper::prompt_token_count(context, prompt);
  });
}

whisper::TranscribeInput batch_input(whisper::Context& context, TranscriptionRequest& request)
{
  return {.ctx = &context,
          .request = &request,
          .samples = {},
          .use_vad = true,
          .permissive_no_speech = false};
}

Transcript decode_buffer(whisper::Context& context, TranscriptionRequest& request,
                         std::span<const float> samples, double speech_seconds)
{
  auto primary_input = batch_input(context, request);
  primary_input.samples = samples;

  // a failed decode is reported here
  if (auto decoded = whisper::transcribe(primary_input); !decoded) {
    std::clog << "whisper_full returned " << decoded.error() << " for " << request.wav_path << "\n";
    return {.text = {}, .reliable = false};
  }

  auto text = whisper::read_output(context);
  if (!vad::looks_suspicious(text, speech_seconds)) {
    return {.text = std::move(text), .reliable = true};
  }

  auto fallback_input = primary_input;
  fallback_input.use_vad = false;
  fallback_input.no_prompt = true;
  fallback_input.deterministic = true;
  fallback_input.beam_search = true;
  if (whisper::transcribe(fallback_input)) {
    auto fallback = whisper::read_output(context);
    if (vad::retry_is_better(text, fallback, speech_seconds)) {
      text = std::move(fallback);
    }
  }

  const bool reliable = !vad::looks_suspicious(text, speech_seconds);
  return {.text = std::move(text), .reliable = reliable};
}

namespace {
auto _decode(const TranscriptionRequest& request, const std::vector<float>& samples)
{
  return ryx::run<"ModelLoadFailed">([&request, &samples] {
           return whisper::load_context(request.model_path)
               .transform([&](whisper::Context context) {
                 auto input = request;
                 const double speech_seconds = whisper::detected_speech_seconds({
                     .vad_model_path = input.vad_model_path,
                     .samples = std::span<const float>(samples),
                 });
                 return decode_buffer(context, input, samples, speech_seconds);
               });
         })
      .ctx(request.model_path);
}
} // namespace

ryx::Result<Transcript, platform::FileFault> run(const TranscriptionRequest& request)
{
  using Outcome = ryx::Result<Transcript, platform::FileFault>;
  const auto failed = [](const auto& failure) -> Outcome {
    const auto& [path] = failure.ctx;
    return ryx::err(
        platform::FileFault{.path = path, .cause = failure.cause, .operation = failure.tag()});
  };
  return audio::read_pcm16_wav(request.wav_path)
      .next([&request](const std::vector<float>& samples) { return _decode(request, samples); })
      .match([](Transcript& transcript) -> Outcome { return ryx::ok(std::move(transcript)); },
             ryx::on<"WavOpenFailed">(failed), ryx::on<"WavStatFailed">(failed),
             ryx::on<"WavSizeInvalid">(failed), ryx::on<"WavReadFailed">(failed),
             ryx::on<"WavCloseFailed">(failed), ryx::on<"RiffInvalid">(failed),
             ryx::on<"ChunksInvalid">(failed), ryx::on<"SampleDataInvalid">(failed),
             ryx::on<"FormatInvalid">(failed), ryx::on<"PcmDecodeFailed">(failed),
             ryx::on<"ModelLoadFailed">([](const auto& failure) -> Outcome {
               const auto& [wav, model] = failure.ctx;
               return ryx::err(platform::FileFault{.path = model,
                                                   .cause = failure.cause,
                                                   .operation = failure.tag()});
             }));
}

} // namespace engine::transcription

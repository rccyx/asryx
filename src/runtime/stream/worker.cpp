#include "runtime/stream/worker.hpp"

#include "engine/transcription/transcription.hpp"
#include "engine/transcription/whisper/api.hpp"
#include "platform/report.hpp"
#include "runtime/session/session.hpp"
#include "runtime/stream/job_store.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <iterator>
#include <optional>
#include <string_view>
#include <utility>

namespace runtime::stream::worker {

namespace {

namespace asr = engine::transcription;
using Purpose = asr::rolling::DecodePurpose;
using Path = std::filesystem::path;
using Clock = std::chrono::steady_clock;

std::string_view _attempt_name(Purpose purpose)
{
  switch (purpose) {
    case Purpose::primary:
      return "primary";
    case Purpose::batch:
      return "full WAV fallback";
    case Purpose::independent:
      return "independent";
    case Purpose::beam:
      return "beam";
    case Purpose::localized:
      return "localized";
    case Purpose::greedy_permissive:
      return "greedy permissive";
    case Purpose::beam_permissive:
      return "beam permissive";
  }
  std::unreachable();
}

ryx::Result<void, int> _transcribe(asr::whisper::TranscribeInput input, std::string_view attempt)
{
  asr::whisper::Timings timings;
  input.timings = &timings;
  const auto started = Clock::now();
  auto decoded = asr::whisper::transcribe(input);
  const auto elapsed =
      std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started);
  std::clog << "rolling: whisper " << attempt << ", " << input.samples.size() << " samples, wall "
            << elapsed.count() << " ms, average per run (ms): encode " << timings.encode_ms
            << ", decode " << timings.decode_ms << ", prompt " << timings.prompt_ms << ", batch "
            << timings.batchd_ms << ", sample " << timings.sample_ms << ", success "
            << bool(decoded) << '\n';
  return decoded;
}

std::vector<asr::rolling::Word> _words(const asr::whisper::Context& context)
{
  auto words = asr::whisper::read_words(context);
  std::vector<asr::rolling::Word> decoded;
  decoded.reserve(words.size());
  std::ranges::transform(words, std::back_inserter(decoded), [](asr::whisper::Word& word) {
    return asr::rolling::Word{.begin = static_cast<std::uint64_t>(word.t0_cs) * 160,
                              .end = static_cast<std::uint64_t>(word.t1_cs) * 160,
                              .text = std::move(word.text),
                              .tokens = std::move(word.tokens),
                              .timed = word.timed,
                              .confidence = word.confidence};
  });
  return decoded;
}

using Decoded = ryx::Result<asr::rolling::Hypothesis, std::error_code>;

Decoded _decode(asr::whisper::TranscribeInput input, Purpose purpose)
{
  input.no_prompt =
      purpose != Purpose::primary && purpose != Purpose::batch && purpose != Purpose::localized;
  input.deterministic = input.no_prompt;
  input.beam_search = purpose == Purpose::beam || purpose == Purpose::beam_permissive;
  input.permissive_no_speech = purpose == Purpose::localized ||
                               purpose == Purpose::beam_permissive ||
                               purpose == Purpose::greedy_permissive;
  const auto attempt = _attempt_name(purpose);
  std::clog << "whisper mode=" << attempt << " prompt=" << !input.no_prompt
            << " beam=" << input.beam_search << " deterministic=" << input.deterministic
            << " permissive=" << input.permissive_no_speech << '\n'
            << std::flush;
  return ryx::run<"WhisperFullFailed">([&] { return _transcribe(input, attempt); })
      .ctx(input.request->model_path)
      .ctx(attempt)
      .match(
          [&]() -> Decoded {
            return ryx::ok(
                asr::rolling::Hypothesis{.words = _words(*input.ctx),
                                         .original = asr::whisper::read_output(*input.ctx)});
          },
          ryx::on<"WhisperFullFailed">([&](const auto& failure) -> Decoded {
            std::error_code error;
            if (std::filesystem::exists(input.request->cancel_marker_path, error)) {
              return ryx::err(std::make_error_code(std::errc::operation_canceled));
            }
            std::clog << '[' << failure.tag() << "] whisper_full status=" << failure.cause
                      << platform::describe(failure.ctx) << '\n';
            return ryx::ok(asr::rolling::Hypothesis{.words = {}, .failure = failure.cause});
          }));
}

asr::rolling::Speech _undecided()
{
  return {.end = 0, .seconds = 0.0, .uncertain = true, .detector_failed = true};
}

// the detector loads lazily, and a detector that can't load or can't decide makes
// every window uncertain rather than failing the recording
class Detector final
{
private:
  std::string _model_path;
  std::optional<asr::whisper::VadContext> _vad;
  bool _unavailable = false;

public:
  explicit Detector(std::string model_path)
      : _model_path(std::move(model_path))
  {
  }

  asr::rolling::Speech inspect(std::span<const float> audio)
  {
    if (!_vad && std::ranges::all_of(audio, [](float sample) { return sample == 0.0F; })) {
      return {.end = 0, .seconds = 0.0};
    }
    if (!_vad && !_unavailable) {
      auto loaded = asr::whisper::load_vad_context(_model_path);
      if (loaded) {
        _vad.emplace(*std::move(loaded));
      }
      else {
        std::clog << "rolling: VAD load failed for " << _model_path << ": "
                  << loaded.error().message() << '\n';
        _unavailable = true;
      }
    }
    if (!_vad) {
      return _undecided();
    }
    auto observed = asr::whisper::speech_activity(*_vad, audio);
    if (!observed) {
      std::clog << "rolling: VAD gave no answer for " << audio.size() << " samples\n";
      return _undecided();
    }
    return {.end = observed->end,
            .seconds = observed->seconds,
            .intervals = std::move(observed->intervals)};
  }
};

} // namespace

ryx::Result<Plan, std::string> plan_model(const Path& dir, const config::Config& cfg)
{
  return model::installed_model(cfg.model).transform([&](const Path& model_path) {
    return Plan{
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

ryx::Result<Plan, Path> plan_vad(Plan& plan)
{
  return model::installed_vad_model().transform([&plan](const Path& vad) {
    plan.request.vad_model_path = vad.string();
    return std::move(plan);
  });
}

ryx::Result<Live, platform::FileFault> open_recording(Plan& plan)
{
  // copied first, because the success path moves the plan out
  const auto wav_path = plan.request.wav_path;
  Capture capture(plan.dir);
  return capture.open()
      .transform([&](engine::audio::WavFollower wav) {
        return Live{.plan = std::move(plan), .capture = std::move(capture), .wav = std::move(wav)};
      })
      .transform_error(platform::at(wav_path));
}

ryx::Result<Transcript, asr::rolling::Fault> follow(Live& live)
{
  auto& request = live.plan.request;
  std::optional<asr::whisper::Context> context;
  Detector detector(request.vad_model_path);
  JobStore store(live.plan.dir);
  std::clog << "recording=" << request.wav_path << " model=" << request.model_path
            << " language=" << request.language << " vad=" << request.vad_model_path
            << " rate=16000 window=400000 stride=320000 prompt_bytes=" << request.prompt.size()
            << '\n'
            << std::flush;
  asr::rolling::Jobs jobs(
      {.decode = [&](asr::rolling::DecodeInput window) -> Decoded {
         if (!context) {
           std::clog << "rolling: loading Whisper model\n" << std::flush;
           auto loaded = ryx::run<"WhisperLoadFailed">(
                             [&] { return asr::whisper::load_context(request.model_path); })
                             .ctx(request.model_path)
                             .match(
                                 [](asr::whisper::Context& model)
                                     -> ryx::Result<asr::whisper::Context, std::error_code> {
                                   return ryx::ok(std::move(model));
                                 },
                                 ryx::on<"WhisperLoadFailed">(
                                     [](const auto& failure)
                                         -> ryx::Result<asr::whisper::Context, std::error_code> {
                                       std::clog << platform::render(failure) << '\n';
                                       return ryx::err(failure.cause);
                                     }));
           if (!loaded) {
             return ryx::err(loaded.error());
           }
           context.emplace(*std::move(loaded));
         }
         auto input = asr::batch_input(*context, request);
         input.samples = window.samples;
         // Internal filtering would load another Silero and remove samples.
         input.use_vad = false;
         input.token_timestamps = true;
         return _decode(input, window.purpose);
       },
       .inspect = [&](std::span<const float> audio) { return detector.inspect(audio); },
       .read =
           [&](asr::rolling::Range range) { return live.wav.read_range(range.begin, range.end); },
       .save =
           [&](const asr::rolling::Job& job) {
             return ryx::run<"WavSyncFailed">([&] { return live.wav.sync(); })
                 .next<"ChunkWriteFailed">([&] { return store.save(job); })
                 .ctx(live.plan.dir / ("chunk-" + std::to_string(job.id) + ".txt"))
                 .match([]() -> ryx::Result<void, std::error_code> { return ryx::ok(); },
                        ryx::on<"WavSyncFailed">(
                            [](const auto& failure) -> ryx::Result<void, std::error_code> {
                              std::clog << platform::render(failure) << '\n';
                              return ryx::err(failure.cause);
                            }),
                        ryx::on<"ChunkWriteFailed">(
                            [](const auto& failure) -> ryx::Result<void, std::error_code> {
                              std::clog << platform::render(failure) << '\n';
                              return ryx::err(failure.cause);
                            }));
           }});
  return live.capture.follow(live.wav, jobs);
}

ryx::Result<void, platform::FileFault> publish(const Path& dir, const Transcript& transcript)
{
  const auto warning = dir / "stream.warning";
  const auto done = dir / "stream.done";
  auto warned = transcript.warning.empty()
                    ? ryx::Result<void, platform::FileFault>(ryx::ok())
                    : platform::write_file(warning, transcript.warning + "\n")
                          .transform_error(platform::at(warning));
  // stream.done goes last, since the controller reads everything once it appears
  return warned.and_then([&] {
    return platform::replace_file(done, transcript.review_only ? "review" : "")
        .transform_error(platform::at(done));
  });
}

} // namespace runtime::stream::worker

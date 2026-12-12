#include "runtime/stream/worker.hpp"

#include "engine/transcription/whisper/api.hpp"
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
    case Purpose::seam:
      return "seam";
    case Purpose::tail_retry:
      return "tail recovery";
    case Purpose::independent:
      return "independent";
    case Purpose::beam:
      return "beam";
    case Purpose::localized:
      return "localized";
    case Purpose::configured:
      return "configured prompt";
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

// a whisper failure is data for the recovery ladder, and only a cancel stops it.
// the ladder swallows the status, so it gets reported here, once
ryx::Result<asr::rolling::Hypothesis, std::error_code>
_decode(asr::whisper::TranscribeInput input, const asr::rolling::Speech& speech, Purpose purpose)
{
  const bool recovery = purpose != Purpose::primary || speech.uncertain || speech.weak;
  input.no_prompt = recovery && purpose != Purpose::configured;
  input.deterministic = recovery;
  input.beam_search = purpose == Purpose::beam || purpose == Purpose::beam_permissive;
  input.permissive_no_speech = purpose == Purpose::beam_permissive;
  const auto attempt = _attempt_name(purpose);
  const auto decoded = _transcribe(input, attempt);
  if (decoded) {
    return ryx::ok(asr::rolling::Hypothesis{.words = _words(*input.ctx)});
  }
  std::error_code ignored;
  if (std::filesystem::exists(input.request->cancel_marker_path, ignored)) {
    return ryx::err(std::make_error_code(std::errc::operation_canceled));
  }
  std::clog << "rolling: whisper_full returned " << decoded.error() << " during " << attempt << " ("
            << input.samples.size() << " samples, model " << input.request->model_path << ")\n";
  return ryx::ok(asr::rolling::Hypothesis{.words = {}, .inference_failed = true});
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
  std::chrono::microseconds _spent{};

public:
  explicit Detector(std::string model_path)
      : _model_path(std::move(model_path))
  {
  }

  // VAD time since the last call, for the per decode timing line
  std::chrono::microseconds take_spent()
  {
    return std::exchange(_spent, {});
  }

  asr::rolling::Speech inspect(std::span<const float> audio)
  {
    if (std::ranges::all_of(audio, [](float sample) { return sample == 0.0F; })) {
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
    const auto started = Clock::now();
    auto observed = asr::whisper::speech_activity(*_vad, audio);
    const bool primary_failed = !observed;
    const bool primary_negative = observed && observed->end == 0;
    if (!observed || observed->end == 0) {
      observed = asr::whisper::speech_activity(*_vad, audio, asr::whisper::SpeechMode::sensitive);
    }
    _spent += std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - started);
    if (!observed) {
      std::clog << "rolling: VAD gave no answer for " << audio.size() << " samples\n";
      return _undecided();
    }
    return {.end = observed->end,
            .seconds = observed->seconds,
            .intervals = std::move(observed->intervals),
            .uncertain = primary_failed && observed->end == 0,
            .detector_failed = primary_failed && observed->end == 0,
            .weak = primary_negative && observed->end != 0};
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
  asr::rolling::Jobs jobs(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt,
          const asr::rolling::Speech& speech, Purpose purpose) {
        const auto started = Clock::now();
        auto decoded = _decode({.ctx = &*context,
                                .request = &request,
                                .samples = audio,
                                .use_vad = false,
                                .permissive_no_speech = false,
                                .prompt_override = {},
                                .token_timestamps = true,
                                .prompt_tokens = prompt},
                               speech, purpose);
        std::clog
            << "rolling: decoded " << audio.size() << " samples in "
            << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count()
            << " ms, VAD since previous decode: "
            << std::chrono::duration_cast<std::chrono::milliseconds>(detector.take_spent()).count()
            << " ms\n"
            << std::flush;
        return decoded;
      },
      [&](std::span<const float> audio) { return detector.inspect(audio); },
      [&]() {
        std::clog << "rolling: loading Whisper model\n" << std::flush;
        return asr::whisper::load_context(request.model_path)
            .and_then([&](asr::whisper::Context loaded) {
              context.emplace(std::move(loaded));
              return asr::whisper::tokenize_prompt(*context, request.prompt);
            });
      },
      [&](std::uint64_t begin, std::uint64_t end) { return live.wav.read_range(begin, end); },
      [&](const asr::rolling::Job& job) {
        return live.wav.sync().and_then([&] { return store.save(job); });
      },
      [&](std::uint64_t id) { return store.load(id); });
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
  return warned.and_then(
      [&done] { return platform::write_file(done, "").transform_error(platform::at(done)); });
}

} // namespace runtime::stream::worker

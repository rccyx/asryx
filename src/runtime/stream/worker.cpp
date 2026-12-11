#include "runtime/stream/worker.hpp"

#include "config/config.hpp"
#include "engine/audio/wav/follow.hpp"
#include "engine/engine.hpp"
#include "engine/transcription/rolling/jobs.hpp"
#include "engine/transcription/transcription.hpp"
#include "engine/transcription/vad/speech.hpp"
#include "engine/transcription/whisper/api.hpp"
#include "model/model.hpp"
#include "runtime/session/session.hpp"
#include "runtime/stream/job_store.hpp"
#include "runtime/stream/stream.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <iostream>
#include <iterator>
#include <optional>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <utility>

namespace runtime::stream::worker {

namespace {

namespace asr = engine::transcription;
using Purpose = asr::rolling::DecodePurpose;
using Path = std::filesystem::path;

yx::Result<engine::TranscriptionRequest> _request_for(const Path& dir)
{
  YX_TRY(cfg, config::load_config());
  YX_TRY(language, model::transcription_language_for(cfg));
  YX_TRY(model_path, model::get_model_path(cfg.model));
  YX_TRY(vad, model::get_vad_model_path());
  return yx::ok(engine::TranscriptionRequest{
      .model_path = std::move(model_path),
      .vad_model_path = std::move(vad),
      .wav_path = session::recorder_wav_path(dir).string(),
      .language = std::move(language),
      .prompt = std::move(cfg.prompt),
      .cancel_marker_path = session::cancel_marker_path(dir).string(),
  });
}

bool _transcribe(asr::whisper::TranscribeInput input, std::string_view attempt)
{
  asr::whisper::Timings timings;
  input.timings = &timings;
  const auto started = std::chrono::steady_clock::now();
  const bool success = asr::whisper::transcribe(input);
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::steady_clock::now() - started);
  std::clog << "rolling: whisper " << attempt << ", " << input.samples.size() << " samples, wall "
            << elapsed.count() << " ms, average per run (ms): encode " << timings.encode_ms
            << ", decode " << timings.decode_ms << ", prompt " << timings.prompt_ms << ", batch "
            << timings.batchd_ms << ", sample " << timings.sample_ms << ", success " << success
            << '\n';
  return success;
}

yx::Result<std::vector<asr::rolling::Word>> _decode(asr::whisper::TranscribeInput input,
                                                    asr::rolling::Speech speech, Purpose purpose)
{
  const bool recovery = purpose != Purpose::primary || speech.uncertain || speech.weak;
  input.no_prompt = recovery && purpose != Purpose::configured;
  input.deterministic = recovery;
  input.beam_search = purpose == Purpose::beam || purpose == Purpose::beam_permissive;
  input.permissive_no_speech = purpose == Purpose::beam_permissive;
  const std::string_view attempt = purpose == Purpose::primary           ? "primary"
                                   : purpose == Purpose::seam            ? "seam"
                                   : purpose == Purpose::tail_retry      ? "tail recovery"
                                   : purpose == Purpose::independent     ? "independent"
                                   : purpose == Purpose::beam            ? "beam"
                                   : purpose == Purpose::configured      ? "configured prompt"
                                   : purpose == Purpose::beam_permissive ? "beam permissive"
                                                                         : "localized";
  if (!_transcribe(input, attempt)) {
    if (!input.request->cancel_marker_path.empty() &&
        std::filesystem::exists(input.request->cancel_marker_path))
    {
      return yx::fail(yx::ErrorCode::cancelled, "rolling transcription cancelled");
    }
    return yx::fail(yx::ErrorCode::transcription, "rolling Whisper decode failed");
  }
  auto words = asr::whisper::read_words(*input.ctx);
  std::vector<asr::rolling::Word> decoded;
  decoded.reserve(words.size());
  std::transform(words.begin(), words.end(), std::back_inserter(decoded),
                 [](asr::whisper::Word& word) {
                   return asr::rolling::Word{.begin = static_cast<std::uint64_t>(word.t0_cs) * 160,
                                             .end = static_cast<std::uint64_t>(word.t1_cs) * 160,
                                             .text = std::move(word.text),
                                             .tokens = std::move(word.tokens),
                                             .timed = word.timed,
                                             .confidence = word.confidence};
                 });
  return yx::ok(std::move(decoded));
}

class CaptureObservation final
{
private:
  std::optional<std::chrono::steady_clock::time_point> _missing_since;
  bool _notified = false;

public:
  void observe(const Path& dir)
  {
    if (std::filesystem::exists(dir / "stream.finish") ||
        std::filesystem::exists(dir / "stream.stopping"))
    {
      return;
    }
    if (stream::live_recorder_pid(dir)) {
      _missing_since.reset();
      _notified = false;
      return;
    }

    // PID visibility is not an end-of-stream signal. The controller alone
    // publishes stream.finish, after verifying capture has stopped.
    const auto now = std::chrono::steady_clock::now();
    if (!_missing_since) {
      _missing_since = now;
    }
    if (!_notified && now - *_missing_since >= std::chrono::seconds(1)) {
      std::clog << "rolling: recorder unavailable, waiting for stop or resume\n" << std::flush;
      yx::ignore_failure(
          engine::send_notification("recording interrupted (press hotkey to finish)"));
      _notified = true;
    }
  }
};

yx::Result<engine::audio::WavFollower> _open_wav(const Path& dir, CaptureObservation& capture)
{
  while (!session::cancel_requested(dir)) {
    capture.observe(dir);
    if (!std::filesystem::exists(dir / "stream.stopping") ||
        std::filesystem::exists(dir / "stream.finish"))
    {
      auto opened = engine::audio::WavFollower::open(session::recorder_wav_path(dir));
      if (opened || std::filesystem::exists(dir / "stream.finish")) {
        return opened;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  return yx::fail(yx::ErrorCode::cancelled, "rolling transcription cancelled");
}

yx::Result<Transcript> _finish(engine::audio::WavFollower& wav, asr::rolling::Jobs& jobs,
                               const Path& dir, std::string warning)
{
  YX_TRY(jobs.seal_tail());
  if (jobs.audio_end() != wav.samples_read()) {
    return yx::fail(yx::ErrorCode::transcription, "rolling audio coverage mismatch");
  }
  if (!wav.complete() && warning.empty()) {
    warning = "recording did not reach finalized PCM end";
  }
  while (jobs.pending()) {
    if (session::cancel_requested(dir)) {
      return yx::fail(yx::ErrorCode::cancelled, "rolling transcription cancelled");
    }
    YX_TRY(jobs.recover_one());
  }
  TranscriptFile file(dir / "transcript.txt");
  if (!file.valid()) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot create rolling transcript");
  }
  YX_TRY(complete, jobs.assemble([&](std::string_view text) { return file.append(text); }));
  YX_TRY(JobStore(dir).write_coverage(jobs.count(), jobs.audio_end()));
  if (!complete) {
    warning += (warning.empty() ? "" : ". ");
    warning += "unresolved speech or overlap (see chunk records)";
  }
  return yx::ok(Transcript{.warning = std::move(warning)});
}

yx::Result<Transcript> _follow(const Path& dir, engine::audio::WavFollower& wav,
                               asr::rolling::Jobs& jobs, CaptureObservation& capture)
{
  std::string warning;
  while (!session::cancel_requested(dir)) {
    capture.observe(dir);
    const bool finished = std::filesystem::exists(dir / "stream.finish");
    if (!finished && std::filesystem::exists(dir / "stream.stopping")) {
      std::this_thread::sleep_for(std::chrono::milliseconds(40));
      continue;
    }
    auto audio = wav.read(finished);
    if (!audio && finished && std::filesystem::exists(dir / "stream.pid")) {
      if (audio.error().code == yx::ErrorCode::audio_format && warning.empty()) {
        warning = audio.error().message;
        const auto recovered = wav.recover_tail();
        if (recovered) {
          warning += ". Recovered available PCM";
          continue;
        }
        warning += ". " + recovered.error().message;
      }
      if (warning.empty()) {
        warning = audio.error().message;
      }
      return _finish(wav, jobs, dir, warning + ". Transcript covers audio already read");
    }
    if (!audio) {
      return std::unexpected(audio.error());
    }
    if (!audio->empty()) {
      const auto before = jobs.count();
      YX_TRY(jobs.append(*audio));
      // Give old recovery jobs one turn after a new primary window, even
      // if capture is continuously producing data. New work stays moving.
      if (jobs.count() != before && jobs.pending()) {
        YX_TRY(jobs.recover_one());
      }
      continue;
    }
    if (finished) {
      return _finish(wav, jobs, dir, std::move(warning));
    }
    if (jobs.pending()) {
      YX_TRY(jobs.recover_one());
      continue;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  return yx::fail(yx::ErrorCode::cancelled, "rolling transcription cancelled");
}

} // namespace

yx::Result<Transcript> compute(const Path& dir)
{
  YX_TRY(request, _request_for(dir));
  std::optional<asr::whisper::Context> context;
  std::optional<asr::whisper::VadContext> vad;
  bool vad_unavailable = false;
  std::chrono::microseconds vad_time{};
  CaptureObservation capture;
  YX_TRY(wav, _open_wav(dir, capture));
  JobStore store(dir);
  asr::rolling::Jobs jobs(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt,
          asr::rolling::Speech speech, Purpose purpose) {
        const auto start = std::chrono::steady_clock::now();
        auto decoded = _decode({.ctx = &*context,
                                .request = &request,
                                .samples = audio,
                                .use_vad = false,
                                .permissive_no_speech = false,
                                .prompt_override = {},
                                .token_timestamps = true,
                                .prompt_tokens = prompt},
                               speech, purpose);
        if (decoded) {
          const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - start);
          std::clog << "rolling: decoded " << audio.size() << " samples in " << elapsed.count()
                    << " ms, VAD since previous decode: "
                    << std::chrono::duration_cast<std::chrono::milliseconds>(vad_time).count()
                    << " ms\n"
                    << std::flush;
        }
        vad_time = {};
        return decoded;
      },
      [&](std::span<const float> audio) -> yx::Result<asr::rolling::Speech> {
        const auto start = std::chrono::steady_clock::now();
        if (std::ranges::all_of(audio, [](float sample) { return sample == 0.0F; })) {
          return yx::ok(asr::rolling::Speech{.end = 0, .seconds = 0.0});
        }
        if (!vad && !vad_unavailable) {
          auto loaded = asr::whisper::load_vad_context(request.vad_model_path);
          if (loaded) {
            vad.emplace(std::move(*loaded));
          }
          else {
            std::clog << "rolling: VAD load failed: " << loaded.error().message << '\n';
            vad_unavailable = true;
          }
        }
        if (!vad) {
          return yx::ok(asr::rolling::Speech{.end = 0,
                                             .seconds = 0.0,
                                             .uncertain = true,
                                             .detector_failed = true});
        }
        auto observed = asr::whisper::speech_activity(*vad, audio);
        const bool primary_failed = !observed;
        const bool primary_negative = observed && observed->end == 0;
        if (!observed || observed->end == 0) {
          observed =
              asr::whisper::speech_activity(*vad, audio, asr::whisper::SpeechMode::sensitive);
        }
        vad_time += std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start);
        if (!observed) {
          std::clog << "rolling: VAD failed: " << observed.error().message << '\n';
          return yx::ok(asr::rolling::Speech{.end = 0,
                                             .seconds = 0.0,
                                             .uncertain = true,
                                             .detector_failed = true});
        }
        return yx::ok(asr::rolling::Speech{.end = observed->end,
                                           .seconds = observed->seconds,
                                           .intervals = std::move(observed->intervals),
                                           .uncertain = primary_failed && observed->end == 0,
                                           .detector_failed = primary_failed && observed->end == 0,
                                           .weak = primary_negative && observed->end != 0});
      },
      [&]() -> yx::Result<std::vector<std::int32_t>> {
        std::clog << "rolling: loading Whisper model\n" << std::flush;
        YX_TRY(loaded, asr::whisper::load_context(request.model_path));
        context.emplace(std::move(loaded));
        return asr::whisper::tokenize_prompt(*context, request.prompt);
      },
      [&](std::uint64_t begin, std::uint64_t end) { return wav.read_range(begin, end); },
      [&](const asr::rolling::Job& job) -> yx::Result<void> {
        YX_TRY(wav.sync());
        return store.save(job);
      },
      [&](std::uint64_t id) { return store.load(id); });
  return _follow(dir, wav, jobs, capture);
}

} // namespace runtime::stream::worker

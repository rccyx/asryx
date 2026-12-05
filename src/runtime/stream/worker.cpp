#include "runtime/stream/worker.hpp"

#include "config/config.hpp"
#include "engine/audio/wav/follow.hpp"
#include "engine/engine.hpp"
#include "engine/transcription/rolling/rolling.hpp"
#include "engine/transcription/vad/speech.hpp"
#include "engine/transcription/whisper/api.hpp"
#include "model/model.hpp"
#include "runtime/session/session.hpp"
#include "runtime/stream/stream.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <iostream>
#include <iterator>
#include <optional>
#include <thread>
#include <unistd.h>
#include <utility>

namespace runtime::stream::worker {

namespace {

namespace asr = engine::transcription;
using Path = std::filesystem::path;

yx::Result<engine::TranscriptionRequest> _request_for(const Path& dir)
{
  const auto cfg = config::load_config();
  if (!cfg) {
    return std::unexpected(cfg.error());
  }
  const auto language = model::transcription_language_for(*cfg);
  if (!language) {
    return std::unexpected(language.error());
  }
  const auto model_path = model::get_model_path(cfg->model);
  if (!model_path) {
    return std::unexpected(model_path.error());
  }
  const auto vad = model::get_vad_model_path();
  if (!vad) {
    return std::unexpected(vad.error());
  }
  return yx::ok(engine::TranscriptionRequest{
      .model_path = *model_path,
      .vad_model_path = *vad,
      .wav_path = session::recorder_wav_path(dir).string(),
      .language = *language,
      .prompt = cfg->prompt,
      .cancel_marker_path = session::cancel_marker_path(dir).string(),
  });
}

yx::Result<std::vector<asr::rolling::Word>> _decode(asr::whisper::TranscribeInput input,
                                                    asr::rolling::Speech speech)
{
  // Keep Whisper timestamps on the original PCM timeline, including silence.
  if (!asr::whisper::transcribe(input)) {
    return yx::fail(yx::ErrorCode::transcription, "rolling Whisper decode failed");
  }
  auto words = asr::whisper::read_words(*input.ctx);
  const auto text = asr::whisper::read_output(*input.ctx);
  if (asr::vad::looks_suspicious(text, speech.seconds)) {
    input.permissive_no_speech = true;
    // Retry without carrying forward possibly hallucinated conversation context.
    input.prompt_tokens = {};
    input.prompt_override = input.request->prompt;
    if (asr::whisper::transcribe(input) &&
        asr::vad::retry_is_better(text, asr::whisper::read_output(*input.ctx), speech.seconds))
    {
      words = asr::whisper::read_words(*input.ctx);
    }
  }

  std::vector<asr::rolling::Word> decoded;
  decoded.reserve(words.size());
  std::transform(words.begin(), words.end(), std::back_inserter(decoded),
                 [](asr::whisper::Word& word) {
                   return asr::rolling::Word{.begin = static_cast<std::uint64_t>(word.t0_cs) * 160,
                                             .end = static_cast<std::uint64_t>(word.t1_cs) * 160,
                                             .text = std::move(word.text),
                                             .tokens = std::move(word.tokens),
                                             .timed = word.timed};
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
      std::clog << "rolling: recorder unavailable; waiting for stop or resume\n" << std::flush;
      yx::ignore_failure(engine::send_notification(
          "recording unavailable; press hotkey to finish captured audio"));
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

class TranscriptFile final
{
private:
  int _fd;

public:
  explicit TranscriptFile(const Path& path)
      : _fd(::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600))
  {
  }
  TranscriptFile(const TranscriptFile&) = delete;
  TranscriptFile& operator=(const TranscriptFile&) = delete;
  ~TranscriptFile()
  {
    if (_fd >= 0) {
      ::close(_fd);
    }
  }
  [[nodiscard]] bool valid() const
  {
    return _fd >= 0;
  }

  yx::Result<void> append(std::string_view text) const
  {
    while (!text.empty()) {
      const auto bytes = ::write(_fd, text.data(), text.size());
      if (bytes < 0 && errno == EINTR) {
        continue;
      }
      if (bytes <= 0) {
        return yx::fail(yx::ErrorCode::filesystem, "cannot save rolling transcript");
      }
      text.remove_prefix(static_cast<std::size_t>(bytes));
    }
    int status = 0;
    do {
      status = ::fdatasync(_fd);
    } while (status < 0 && errno == EINTR);
    if (status != 0) {
      return yx::fail(yx::ErrorCode::filesystem, "cannot sync rolling transcript");
    }
    return yx::ok();
  }
};

struct FollowInput
{
  engine::audio::WavFollower wav;
  asr::rolling::Processor processor;
};

yx::Result<Transcript> _finish(FollowInput& input, TranscriptFile& file, std::string warning)
{
  YX_TRY(text, input.processor.finish());
  YX_TRY(input.wav.sync());
  YX_TRY(file.append(text));
  if (input.processor.ambiguous()) {
    warning += (warning.empty() ? "" : "; ");
    warning += "unresolved overlap disagreement; review retained audio";
  }
  return yx::ok(Transcript{.warning = std::move(warning)});
}

yx::Result<Transcript> _follow(const Path& dir, FollowInput input, CaptureObservation& capture)
{
  TranscriptFile file(dir / "transcript.txt");
  if (!file.valid()) {
    return yx::fail(yx::ErrorCode::filesystem, "cannot create rolling transcript");
  }
  auto& [wav, processor] = input;
  std::string warning;
  while (!session::cancel_requested(dir)) {
    // Only this marker authorizes final reads. It is published after capture
    // shutdown, and cannot disappear while the worker is still running.
    capture.observe(dir);
    const bool finished = std::filesystem::exists(dir / "stream.finish");
    if (!finished && std::filesystem::exists(dir / "stream.stopping")) {
      std::this_thread::sleep_for(std::chrono::milliseconds(40));
      continue;
    }
    auto audio = wav.read(finished);
    if (!audio && finished && std::filesystem::exists(dir / "stream.pid")) {
      // A killed recorder may not have rewritten its WAV lengths. Recover
      // complete PCM samples from the existing offset, never from the start.
      if (audio.error().code == yx::ErrorCode::audio_format && warning.empty()) {
        warning = audio.error().message;
        const auto recovered = wav.recover_tail();
        if (recovered) {
          warning += "; recovered available PCM";
          continue;
        }
        warning += "; " + recovered.error().message;
      }
      if (warning.empty()) {
        warning = audio.error().message;
      }
      return _finish(input, file, warning + "; transcript covers audio already read");
    }
    if (!audio) {
      return std::unexpected(audio.error());
    }
    if (!audio->empty()) {
      const auto appended = processor.append(*audio);
      if (!appended) {
        return std::unexpected(appended.error());
      }
      const auto text = processor.take_committed();
      if (!text.empty()) {
        YX_TRY(wav.sync());
        YX_TRY(file.append(text));
      }
      continue;
    }
    if (finished) {
      return _finish(input, file, std::move(warning));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  return yx::fail(yx::ErrorCode::cancelled, "rolling transcription cancelled");
}

} // namespace

yx::Result<Transcript> compute(const Path& dir)
{
  auto request = _request_for(dir);
  if (!request) {
    return std::unexpected(request.error());
  }
  auto context = asr::whisper::load_context(request->model_path);
  if (!context) {
    return std::unexpected(context.error());
  }
  auto vad = asr::whisper::load_vad_context(request->vad_model_path);
  if (!vad) {
    return std::unexpected(vad.error());
  }
  YX_TRY(initial_prompt, asr::whisper::tokenize_prompt(*context, request->prompt));
  asr::rolling::Processor processor(
      [&](std::span<const float> audio, std::span<const std::int32_t> prompt,
          asr::rolling::Speech speech) {
        const auto start = std::chrono::steady_clock::now();
        auto decoded = _decode({.ctx = &*context,
                                .request = &*request,
                                .samples = audio,
                                .use_vad = false,
                                .permissive_no_speech = false,
                                .prompt_override = {},
                                .token_timestamps = true,
                                .prompt_tokens = prompt},
                               speech);
        if (decoded) {
          const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now() - start);
          std::clog << "rolling: decoded " << audio.size() << " samples in " << elapsed.count()
                    << " ms\n"
                    << std::flush;
        }
        return decoded;
      },
      [&](std::span<const float> audio) {
        return asr::whisper::speech_activity(*vad, audio)
            .transform([](const asr::whisper::SpeechActivity& activity) {
              return asr::rolling::Speech{.end = activity.end, .seconds = activity.seconds};
            });
      },
      std::move(initial_prompt));
  CaptureObservation capture;
  auto wav = _open_wav(dir, capture);
  if (!wav) {
    return std::unexpected(wav.error());
  }
  return _follow(dir, {.wav = std::move(*wav), .processor = std::move(processor)}, capture);
}

} // namespace runtime::stream::worker

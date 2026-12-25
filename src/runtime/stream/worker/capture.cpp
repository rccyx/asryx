#include "runtime/stream/worker/capture.hpp"

#include "engine/engine.hpp"
#include "platform/fs.hpp"
#include "platform/report.hpp"
#include "runtime/session/session.hpp"
#include "runtime/stream/job_store.hpp"
#include "runtime/stream/stream.hpp"

#include <iostream>
#include <ryx/ryx.hpp>
#include <span>
#include <string_view>
#include <thread>
#include <utility>

namespace runtime::stream::worker {
namespace {

namespace rolling = engine::transcription::rolling;
using Path = std::filesystem::path;
using Step = ryx::Result<void, rolling::Fault>;

constexpr auto POLL = std::chrono::milliseconds(40);

bool _marked(const Path& dir, std::string_view marker)
{
  return std::filesystem::exists(dir / marker);
}

std::error_code _cancelled()
{
  return std::make_error_code(std::errc::operation_canceled);
}

struct Reading
{
  rolling::Jobs& jobs;
  engine::audio::WavFollower& wav;
  const Path& dir;
  std::string warning{};

  [[nodiscard]] rolling::Fault fault(std::error_code cause,
                                     std::string_view operation = "capture") const
  {
    const auto end = jobs.audio_end();
    return {.job = jobs.count(), .begin = end, .end = end, .cause = cause, .operation = operation};
  }

  [[nodiscard]] Step checkpoint() const
  {
    return JobStore(dir)
        .transcript(jobs.transcript())
        .transform_error(
            [this](std::error_code cause) { return fault(cause, "TranscriptCheckpointFailed"); });
  }

  [[nodiscard]] Step retry_one() const
  {
    return jobs.recover_one().and_then([this] { return checkpoint(); });
  }

  [[nodiscard]] Step retry_all() const
  {
    auto step = checkpoint();
    while (step && jobs.pending()) {
      if (session::cancel_requested(dir)) {
        return ryx::err(fault(_cancelled()));
      }
      step = retry_one();
    }
    return step;
  }

  [[nodiscard]] Step append(std::span<const float> audio, bool finished) const
  {
    const auto before = jobs.count();
    auto step = jobs.append(audio);
    if (!step || jobs.count() == before) {
      return step;
    }
    step = checkpoint();
    return step && !finished && jobs.pending() ? retry_one() : step;
  }

  [[nodiscard]] Step idle() const
  {
    if (jobs.pending()) {
      return retry_one();
    }
    std::this_thread::sleep_for(POLL);
    return ryx::ok();
  }

  bool salvage(std::error_code cause)
  {
    if (warning.empty() && cause == std::errc::illegal_byte_sequence) {
      warning = "invalid WAV extent in finalized recording";
      const auto recovered = wav.recover_tail();
      if (recovered) {
        warning += ". Recovered available PCM";
        return true;
      }
      warning += ". " + recovered.error().message();
    }
    else if (warning.empty()) {
      warning = "cannot read finalized WAV: " + cause.message();
    }
    warning += ". Transcript covers audio already read";
    return false;
  }

  // true once the recording has no more audio to give
  ryx::Result<bool, rolling::Fault> advance(bool finished)
  {
    const auto audio = wav.read(finished);
    if (!audio) {
      if (!finished || !_marked(dir, "stream.pid")) {
        return ryx::err(fault(audio.error()));
      }
      return ryx::ok(!salvage(audio.error()));
    }
    if (audio->empty() && finished) {
      return ryx::ok(true);
    }
    return (audio->empty() ? idle() : append(*audio, finished)).transform([] { return false; });
  }

  ryx::Result<Transcript, rolling::Fault> finish()
  {
    using Outcome = ryx::Result<Transcript, rolling::Fault>;
    if (!wav.complete() && warning.empty()) {
      warning = "recording did not reach finalized PCM end";
    }
    std::clog << "stop wav_samples=" << wav.samples_read()
              << " processed_samples=" << jobs.audio_end() << " finalized=" << wav.complete()
              << " warning=" << warning << '\n'
              << std::flush;
    const auto failed = [](const auto& failure) -> Outcome {
      std::clog << platform::render(failure) << '\n' << std::flush;
      return ryx::err(failure.cause);
    };
    return ryx::run<"TailFailed">([this] { return jobs.seal_tail(); })
        .next<"SampleCountMismatch">([this]() -> Step {
          if (jobs.audio_end() != wav.samples_read()) {
            return ryx::err(
                fault(std::make_error_code(std::errc::bad_message), "SampleCountMismatch"));
          }
          return ryx::ok();
        })
        .next<"RecoveryFailed">([this] { return retry_all(); })
        .next<"AssemblyFailed">([this] {
          return jobs.assemble(
              [this](std::string_view text) { return JobStore(dir).transcript(text); });
        })
        .next<"CoverageFailed">([this](bool complete) {
          if (!complete) {
            warning += warning.empty() ? "" : ". ";
            warning += "incomplete transcription (see unresolved.tsv and stream.err)";
          }
          return JobStore(dir).write_coverage(jobs.count(), jobs.audio_end());
        })
        .next<"UnresolvedWriteFailed">([this] {
          return platform::replace_file(dir / "unresolved.tsv", jobs.unresolved())
              .transform_error(
                  [this](std::error_code cause) { return fault(cause, "UnresolvedWriteFailed"); });
        })
        .ctx(dir)
        .match([this]() -> Outcome { return ryx::ok(Transcript{.warning = std::move(warning)}); },
               ryx::on<"TailFailed">(failed), ryx::on<"SampleCountMismatch">(failed),
               ryx::on<"RecoveryFailed">(failed), ryx::on<"AssemblyFailed">(failed),
               ryx::on<"CoverageFailed">(failed), ryx::on<"UnresolvedWriteFailed">(failed));
  }
};

bool _waiting_for_header(const Path& dir, std::error_code cause)
{
  return !_marked(dir, "stream.finish") && (cause == std::errc::illegal_byte_sequence ||
                                            cause == std::errc::no_such_file_or_directory);
}

} // namespace

Capture::Capture(Path dir)
    : _dir(std::move(dir))
{
}

void Capture::_watch_recorder()
{
  if (_marked(_dir, "stream.finish") || _marked(_dir, "stream.stopping")) {
    return;
  }
  if (stream::live_recorder_pid(_dir)) {
    _missing_since.reset();
    _notified = false;
    return;
  }

  const auto now = std::chrono::steady_clock::now();
  if (!_missing_since) {
    _missing_since = now;
  }
  if (!_notified && now - *_missing_since >= std::chrono::seconds(1)) {
    std::clog << "rolling: recorder unavailable, waiting for stop or resume\n" << std::flush;
    engine::notify("recording interrupted (press hotkey to finish)");
    _notified = true;
  }
}

ryx::Result<engine::audio::WavFollower, std::error_code> Capture::open()
{
  while (!session::cancel_requested(_dir)) {
    _watch_recorder();
    if (_marked(_dir, "stream.stopping") && !_marked(_dir, "stream.finish")) {
      std::this_thread::sleep_for(POLL);
      continue;
    }
    auto opened = engine::audio::WavFollower::open(session::recorder_wav_path(_dir));
    if (opened || !_waiting_for_header(_dir, opened.error())) {
      return opened;
    }
    std::this_thread::sleep_for(POLL);
  }
  return ryx::err(_cancelled());
}

ryx::Result<Transcript, rolling::Fault> Capture::follow(engine::audio::WavFollower& wav,
                                                        rolling::Jobs& jobs)
{
  Reading reading{.jobs = jobs, .wav = wav, .dir = _dir};
  while (!session::cancel_requested(_dir)) {
    _watch_recorder();
    const bool finished = _marked(_dir, "stream.finish");
    if (!finished && _marked(_dir, "stream.stopping")) {
      std::this_thread::sleep_for(POLL);
      continue;
    }
    const auto done = reading.advance(finished);
    if (!done) {
      return ryx::err(done.error());
    }
    if (*done) {
      return reading.finish();
    }
  }
  return ryx::err(reading.fault(_cancelled()));
}

} // namespace runtime::stream::worker

#include "runtime/stream/worker/capture.hpp"

#include "engine/engine.hpp"
#include "platform/fs.hpp"
#include "platform/report.hpp"
#include "runtime/session/session.hpp"
#include "runtime/stream/job_store.hpp"
#include "runtime/stream/stream.hpp"

#include <iostream>
#include <optional>
#include <ryx/ryx.hpp>
#include <thread>
#include <utility>

namespace runtime::stream::worker {
namespace {

namespace rolling = engine::transcription::rolling;
using Path = std::filesystem::path;

std::error_code _cancelled()
{
  return std::make_error_code(std::errc::operation_canceled);
}

// a fault past the last job, where audio that never became a job sits
rolling::Fault _past(const rolling::Jobs& jobs, std::error_code cause)
{
  return {.job = jobs.count(), .begin = jobs.audio_end(), .end = jobs.audio_end(), .cause = cause};
}

ryx::Result<void, rolling::Fault> _drain(rolling::Jobs& jobs, const Path& dir)
{
  while (jobs.pending()) {
    if (session::cancel_requested(dir)) {
      return ryx::err(_past(jobs, _cancelled()));
    }
    if (auto recovered = jobs.recover_one(); !recovered) {
      return recovered;
    }
  }
  return ryx::ok();
}

ryx::Result<Transcript, rolling::Fault> _finish(const engine::audio::WavFollower& wav,
                                                rolling::Jobs& jobs, const Path& dir,
                                                std::string warning)
{
  if (!wav.complete() && warning.empty()) {
    warning = "recording did not reach finalized PCM end";
  }
  using Outcome = ryx::Result<Transcript, rolling::Fault>;
  const auto failed = [&](const auto& failure) -> Outcome {
    auto fault = failure.cause;
    std::clog << platform::render(failure) << '\n' << std::flush;
    return ryx::err(fault);
  };
  const auto write_failed = [&](const auto& failure) -> Outcome {
    auto fault = _past(jobs, failure.cause);
    std::clog << platform::render(failure) << '\n' << std::flush;
    fault.operation = failure.tag();
    return ryx::err(fault);
  };
  bool complete = false;
  std::clog << "stop wav_samples=" << wav.samples_read()
            << " processed_samples=" << jobs.audio_end() << " finalized=" << wav.complete()
            << " warning=" << warning << '\n'
            << std::flush;
  return ryx::run<"TailFailed">([&] { return jobs.seal_tail(); })
      .next<"SampleCountMismatch">([&]() -> ryx::Result<void, std::error_code> {
        if (jobs.audio_end() != wav.samples_read()) {
          return ryx::err(std::make_error_code(std::errc::bad_message));
        }
        return ryx::ok();
      })
      .next<"RecoveryFailed">([&] { return _drain(jobs, dir); })
      .next<"AssemblyFailed">([&] {
        return jobs.assemble([&](std::string_view text) { return JobStore(dir).transcript(text); });
      })
      .next<"CoverageFailed">([&](bool settled) {
        complete = settled;
        return JobStore(dir).write_coverage(jobs.count(), jobs.audio_end());
      })
      .next<"UnresolvedWriteFailed">(
          [&] { return platform::replace_file(dir / "unresolved.tsv", jobs.unresolved()); })
      .ctx(dir)
      .match(
          [&]() -> Outcome {
            if (!complete) {
              warning += warning.empty() ? "" : ". ";
              warning += "incomplete transcription (see unresolved.tsv and stream.err)";
            }
            const bool review = !complete && jobs.review_only();
            if (review) {
              warning += ". Unverified text kept in transcript.txt for review";
            }
            return ryx::ok(Transcript{.warning = std::move(warning), .review_only = review});
          },
          ryx::on<"TailFailed">(failed), ryx::on<"SampleCountMismatch">(write_failed),
          ryx::on<"RecoveryFailed">(failed), ryx::on<"AssemblyFailed">(failed),
          ryx::on<"CoverageFailed">(failed), ryx::on<"UnresolvedWriteFailed">(write_failed));
}

} // namespace

Capture::Capture(Path dir)
    : _dir(std::move(dir))
{
}

void Capture::observe(const Path& dir)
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
    engine::notify("recording interrupted (press hotkey to finish)");
    _notified = true;
  }
}

ryx::Result<engine::audio::WavFollower, std::error_code> Capture::open()
{
  const auto& dir = _dir;
  while (!session::cancel_requested(dir)) {
    observe(dir);
    if (!std::filesystem::exists(dir / "stream.stopping") ||
        std::filesystem::exists(dir / "stream.finish"))
    {
      auto opened = engine::audio::WavFollower::open(session::recorder_wav_path(dir));
      // the recorder may not have written the file or its header yet, so keep
      // waiting until the controller says capture is over
      const auto cause = opened ? std::error_code{} : opened.error();
      if (opened || std::filesystem::exists(dir / "stream.finish") ||
          (cause != std::errc::illegal_byte_sequence &&
           cause != std::errc::no_such_file_or_directory))
      {
        return opened;
      }
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  return ryx::err(_cancelled());
}

ryx::Result<Transcript, rolling::Fault> Capture::follow(engine::audio::WavFollower& wav,
                                                        rolling::Jobs& jobs)
{
  const auto& dir = _dir;
  std::string warning;
  using Clock = std::chrono::steady_clock;
  auto estimate = std::chrono::milliseconds(500);
  const auto checkpoint = [&]() -> ryx::Result<void, rolling::Fault> {
    return JobStore(dir).transcript(jobs.transcript()).transform_error([&](std::error_code cause) {
      auto fault = _past(jobs, cause);
      fault.operation = "TranscriptCheckpointFailed";
      return fault;
    });
  };
  ryx::Result<void, rolling::Fault> progress = ryx::ok();
  while (progress && !session::cancel_requested(dir)) {
    observe(dir);
    const bool finished = std::filesystem::exists(dir / "stream.finish");
    if (!finished && std::filesystem::exists(dir / "stream.stopping")) {
      std::this_thread::sleep_for(std::chrono::milliseconds(40));
      continue;
    }
    auto audio = wav.read(finished);
    if (!audio && finished && std::filesystem::exists(dir / "stream.pid")) {
      // a finalized WAV with a broken extent still has its PCM, so salvage what's
      // there once, and the transcript says it covers only what was read
      if (audio.error() == std::errc::illegal_byte_sequence && warning.empty()) {
        warning = "invalid WAV extent in finalized recording";
        const auto recovered = wav.recover_tail();
        if (recovered) {
          warning += ". Recovered available PCM";
          continue;
        }
        warning += ". " + recovered.error().message();
      }
      if (warning.empty()) {
        warning = "cannot read finalized WAV: " + audio.error().message();
      }
      return _finish(wav, jobs, dir, warning + ". Transcript covers audio already read");
    }
    if (!audio) {
      return ryx::err(_past(jobs, audio.error()));
    }
    if (!audio->empty()) {
      const auto before = jobs.count();
      const auto started = Clock::now();
      progress = jobs.append(*audio).and_then([&]() -> ryx::Result<void, rolling::Fault> {
        if (jobs.count() == before)
          return ryx::ok();
        estimate = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started);
        return checkpoint();
      });
      continue;
    }
    if (finished) {
      return _finish(wav, jobs, dir, std::move(warning));
    }
    const auto room = std::chrono::milliseconds(jobs.until_primary() * 1000 / rolling::RATE);
    if (jobs.pending() && room > estimate) {
      progress = jobs.recover_one().and_then(checkpoint);
      continue;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  return std::move(progress).and_then([&]() -> ryx::Result<Transcript, rolling::Fault> {
    return ryx::err(_past(jobs, _cancelled()));
  });
}

} // namespace runtime::stream::worker

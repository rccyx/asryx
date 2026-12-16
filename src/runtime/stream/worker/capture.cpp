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
  if (auto saved = JobStore(dir).transcript(jobs.transcript()); !saved)
    return ryx::err(_past(jobs, saved.error()));
  while (jobs.pending()) {
    if (session::cancel_requested(dir)) {
      return ryx::err(_past(jobs, _cancelled()));
    }
    if (auto recovered = jobs.recover_one(); !recovered) {
      return recovered;
    }
    if (auto saved = JobStore(dir).transcript(jobs.transcript()); !saved)
      return ryx::err(_past(jobs, saved.error()));
  }
  return ryx::ok();
}

Transcript _summary(const rolling::Jobs& jobs, bool complete, std::string warning)
{
  if (!complete) {
    warning += warning.empty() ? "" : ". ";
    warning += "incomplete transcription (see unresolved.tsv and stream.err)";
  }
  const bool review = !complete && jobs.review_only();
  if (review) {
    warning += ". Unverified text kept in transcript.txt for review";
  }
  return {.warning = std::move(warning), .review_only = review};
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
      .match([&]() -> Outcome { return ryx::ok(_summary(jobs, complete, std::move(warning))); },
             ryx::on<"TailFailed">(failed), ryx::on<"SampleCountMismatch">(write_failed),
             ryx::on<"RecoveryFailed">(failed), ryx::on<"AssemblyFailed">(failed),
             ryx::on<"CoverageFailed">(failed), ryx::on<"UnresolvedWriteFailed">(write_failed));
}

bool _waiting_for_header(const Path& dir, std::error_code cause)
{
  return !std::filesystem::exists(dir / "stream.finish") &&
         (cause == std::errc::illegal_byte_sequence ||
          cause == std::errc::no_such_file_or_directory);
}

bool _salvage(engine::audio::WavFollower& wav, std::error_code cause, std::string& warning)
{
  // a finalized WAV with a broken extent still has its PCM, so salvage what's
  // there once, and the transcript says it covers only what was read
  if (cause == std::errc::illegal_byte_sequence && warning.empty()) {
    warning = "invalid WAV extent in finalized recording";
    const auto recovered = wav.recover_tail();
    if (recovered) {
      warning += ". Recovered available PCM";
      return true;
    }
    warning += ". " + recovered.error().message();
  }
  if (warning.empty()) {
    warning = "cannot read finalized WAV: " + cause.message();
  }
  return false;
}

class LiveJobs
{
  rolling::Jobs& _jobs;
  const Path& _dir;
  std::chrono::milliseconds _estimate{500};
  std::string _warning;

  ryx::Result<void, rolling::Fault> _checkpoint() const
  {
    return JobStore(_dir)
        .transcript(_jobs.transcript())
        .transform_error([&](std::error_code cause) {
          auto fault = _past(_jobs, cause);
          fault.operation = "TranscriptCheckpointFailed";
          return fault;
        });
  }

  ryx::Result<void, rolling::Fault> _append(std::span<const float> audio)
  {
    using Clock = std::chrono::steady_clock;
    const auto before = _jobs.count();
    const auto started = Clock::now();
    return _jobs.append(audio).and_then([&]() -> ryx::Result<void, rolling::Fault> {
      if (_jobs.count() == before)
        return ryx::ok();
      _estimate = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started);
      return _checkpoint();
    });
  }
  ryx::Result<void, rolling::Fault> _idle() const
  {
    const auto room = std::chrono::milliseconds(_jobs.until_primary() * 1000 / rolling::RATE);
    if (_jobs.pending() && room > _estimate)
      return _jobs.recover_one().and_then([this] { return _checkpoint(); });
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    return ryx::ok();
  }

public:
  LiveJobs(rolling::Jobs& active, const Path& path)
      : _jobs(active)
      , _dir(path)
  {
  }

  // True means the stream is ready for final assembly.
  ryx::Result<bool, rolling::Fault> read(engine::audio::WavFollower& wav, bool finished)
  {
    auto audio = wav.read(finished);
    if (!audio) {
      if (!finished || !std::filesystem::exists(_dir / "stream.pid"))
        return ryx::err(_past(_jobs, audio.error()));
      if (_salvage(wav, audio.error(), _warning))
        return ryx::ok(false);
      _warning += ". Transcript covers audio already read";
      return ryx::ok(true);
    }
    if (!audio->empty())
      return _append(*audio).transform([] { return false; });
    if (finished)
      return ryx::ok(true);
    return _idle().transform([] { return false; });
  }

  ryx::Result<Transcript, rolling::Fault> finish(const engine::audio::WavFollower& wav)
  {
    return _finish(wav, _jobs, _dir, std::move(_warning));
  }
};

bool _stopping(const Path& dir, bool finished)
{
  return !finished && std::filesystem::exists(dir / "stream.stopping");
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
      if (opened || !_waiting_for_header(dir, opened.error()))
        return opened;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  return ryx::err(_cancelled());
}

ryx::Result<Transcript, rolling::Fault> Capture::follow(engine::audio::WavFollower& wav,
                                                        rolling::Jobs& jobs)
{
  const auto& dir = _dir;
  LiveJobs live(jobs, dir);
  ryx::Result<bool, rolling::Fault> done = ryx::ok(false);
  while (done && !*done) {
    if (session::cancel_requested(dir))
      return ryx::err(_past(jobs, _cancelled()));
    observe(dir);
    const bool finished = std::filesystem::exists(dir / "stream.finish");
    if (_stopping(dir, finished)) {
      std::this_thread::sleep_for(std::chrono::milliseconds(40));
      continue;
    }
    done = live.read(wav, finished);
  }
  return std::move(done).and_then([&](bool) { return live.finish(wav); });
}

} // namespace runtime::stream::worker

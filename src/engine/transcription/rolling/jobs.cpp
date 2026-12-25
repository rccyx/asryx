#include "engine/transcription/rolling/jobs.hpp"

#include "engine/transcription/rolling/quality.hpp"
#include "engine/transcription/rolling/reconcile.hpp"

#include <algorithm>
#include <iostream>
#include <utility>

namespace engine::transcription::rolling {

void Jobs::_queue(const Issue& issue)
{
  _retry.push_back(_issues.size());
  _issues.push_back(issue);
}

void Jobs::_join(std::size_t id)
{
  if (id != 0 && id < count()) {
    _joins[id] = reconcile({.left = _jobs[id - 1], .right = _jobs[id]});
  }
}

ryx::Result<void, Fault> Jobs::_save(std::size_t id)
{
  auto& job = _jobs[id];
  const bool open = std::ranges::any_of(
      _issues, [id](const Issue& issue) { return issue.job == id && !issue.resolved; });
  if (open) {
    job.state = CoverageState::unresolved;
  }
  else {
    job.state = job.words.empty() ? CoverageState::likely_silence : CoverageState::recognized;
  }
  return _session.save(job).transform_error([&](std::error_code cause) {
    return Fault{.job = job.id,
                 .begin = job.begin,
                 .end = job.end,
                 .cause = cause,
                 .operation = "save chunk"};
  });
}

void Jobs::_check_fresh(const Job& job, std::span<const Word> words)
{
  if (job.id == 0 || words.empty()) {
    return;
  }
  const Range fresh{_jobs.back().end, job.end};
  const auto speech = _activity(fresh);
  if (speech.seconds >= 0.3 && !speech.uncertain &&
      std::ranges::all_of(words,
                          [&](const Word& word) { return word.timed && word.end <= fresh.begin; }))
  {
    _queue({job.id, fresh, "speech_gap"});
  }
}

static void log_primary(const Job& job)
{
  std::clog << "primary job=" << job.id << " samples=" << job.begin << ".." << job.end
            << " speech_seconds=" << job.speech.seconds << " vad=";
  for (const auto& interval : job.speech.intervals) {
    std::clog << job.begin + interval.begin << ".." << job.begin + interval.end << ' ';
  }
  std::clog << '\n' << std::flush;
}

ryx::Result<void, Fault> Jobs::_seal(std::uint64_t end)
{
  const auto id = count();
  const Range range{_base, end};
  const auto samples = std::span<const float>(_audio).first(end - _base);
  Job job{.id = id, .begin = range.begin, .end = range.end, .speech = _activity(range)};
  log_primary(job);
  const auto save = [&] {
    _jobs.push_back(std::move(job));
    _joins.emplace_back();
    _join(id);
    return _save(id);
  };
  if (std::ranges::all_of(samples, [](float sample) { return sample == 0.0F; }))
    return save();

  const DecodeInput input{.samples = samples, .audio = range, .purpose = DecodePurpose::primary};
  auto primary = _infer(input, id);
  if (!primary) {
    if (primary.error().cause == std::errc::operation_canceled) {
      return ryx::err(primary.error());
    }
    _queue({id, range, "whisper_failed"});
    job.attempt = 1;
    return save();
  }
  job.attempt = 1;
  clear_silence(job, *primary);
  const auto issues = inspect_text(job, *primary);
  for (const auto& issue : issues) {
    _queue(issue);
  }
  if (issues.empty()) {
    _check_fresh(job, primary->words);
  }
  if (vad::content_units(text_of(primary->words)) != 0) {
    job.words = std::move(primary->words);
  }
  return save();
}

} // namespace engine::transcription::rolling

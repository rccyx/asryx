#include "engine/transcription/rolling/jobs.hpp"

#include "engine/transcription/rolling/quality.hpp"
#include "engine/transcription/rolling/reconcile.hpp"

#include <algorithm>
#include <iostream>
#include <utility>

namespace engine::transcription::rolling {

namespace {
bool _merge(Issue& open, const Issue& issue)
{
  if (open.resolved || open.job != issue.job) {
    return false;
  }
  if (issue.reason == "overlap_only" && open.reason == "speech_gap" &&
      open.target.begin <= issue.target.begin && open.target.end >= issue.target.end)
  {
    open.reason = "overlap_only";
    return true;
  }
  if (open.reason != issue.reason) {
    return false;
  }
  if (open.target.begin <= issue.target.end && issue.target.begin <= open.target.end) {
    open.target.begin = std::min(open.target.begin, issue.target.begin);
    open.target.end = std::max(open.target.end, issue.target.end);
    return true;
  }
  return false;
}

bool _needs_replacement(const Issue& issue, std::size_t id)
{
  return !issue.resolved && (issue.job == id || issue.job == id - 1) &&
         (issue.reason == "sparse" || issue.reason == "repetition" ||
          issue.reason == "low_confidence" || issue.reason == "whisper_failed");
}
} // namespace

void Jobs::_queue(const Issue& issue)
{
  std::clog << "suspect job=" << issue.job << " reason=" << issue.reason
            << " samples=" << issue.target.begin << ".." << issue.target.end << '\n';
  for (auto& open : _issues) {
    if (_merge(open, issue))
      return;
  }
  // re-running Whisper can't restore missing detector evidence.
  if (issue.recoverable()) {
    _retry.push_back(_issues.size());
  }
  _issues.push_back(issue);
}

void Jobs::_join(std::size_t id)
{
  if (id == 0 || id >= count()) {
    return;
  }
  auto retained = std::move(_joins[id].retained_bridge);
  auto& old_bridge = _joins[id].bridge;
  retained.insert(retained.end(), old_bridge.begin(), old_bridge.end());
  _joins[id] = {.retained_bridge = std::move(retained), .disputed = true};
  const auto& left = _jobs[id - 1];
  const auto& right = _jobs[id];
  const Boundary boundary{.left = left, .right = right};
  if (std::ranges::any_of(_issues,
                          [id](const Issue& issue) { return _needs_replacement(issue, id); }))
    return;
  auto joined = reconcile(boundary);
  const Range shared{right.begin, left.end};
  const auto unseen = _activity({left.end, right.end});
  if (repeats_tail(boundary) && unseen.seconds >= 0.25 && right.end - left.end >= RATE / 4) {
    _queue({
        .job = id,
        .target = {.begin = left.end, .end = right.end},
        .reason = "overlap_only"
    });
  }
  std::clog << "join job=" << id << " samples=" << shared.begin << ".." << shared.end
            << " trim_left=" << joined.trim_left << " skip_right=" << joined.skip_right
            << " disputed=" << joined.disputed << '\n';
  if (joined.trim_left + _joins[id - 1].skip_right > left.words.size() ||
      (id + 1 < count() && joined.skip_right + _joins[id + 1].trim_left > right.words.size()))
  {
    joined = {.disputed = true};
  }
  if (joined.disputed) {
    _queue({.job = id, .target = shared, .reason = "boundary"});
  }
  joined.retained_bridge = std::move(_joins[id].retained_bridge);
  _joins[id] = std::move(joined);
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

ryx::Result<void, Fault> Jobs::_seal()
{
  const auto id = count();
  const Range range{_base, audio_end()};
  Job job{.id = id, .begin = range.begin, .end = range.end, .speech = _activity(range)};
  std::clog << "primary job=" << id << " samples=" << range.begin << ".." << range.end
            << " speech_seconds=" << job.speech.seconds << " vad=";
  for (const auto& interval : job.speech.intervals) {
    std::clog << range.begin + interval.begin << ".." << range.begin + interval.end << ' ';
  }
  std::clog << '\n' << std::flush;
  const auto save = [&] {
    _jobs.push_back(std::move(job));
    _joins.emplace_back();
    _join(id);
    return _save(id);
  };
  if (std::ranges::all_of(_audio, [](float sample) { return sample == 0.0F; }))
    return save();

  const DecodeInput input{.samples = _audio, .audio = range, .purpose = DecodePurpose::primary};
  return _infer(input, id).and_then([&](Hypothesis primary) {
    job.attempt = 1;
    for (const auto& issue : inspect_text(job, primary)) {
      _queue(issue);
    }
    if (vad::content_units(text_of(primary.words)) != 0) {
      job.words = std::move(primary.words);
    }
    return save();
  });
}

} // namespace engine::transcription::rolling

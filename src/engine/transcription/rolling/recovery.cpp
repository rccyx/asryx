#include "engine/transcription/rolling/jobs.hpp"
#include "engine/transcription/rolling/quality.hpp"
#include "engine/transcription/rolling/reconcile.hpp"

#include <algorithm>
#include <iostream>
#include <utility>

namespace engine::transcription::rolling {

void Jobs::_reschedule(std::size_t index)
{
  _retry.pop_front();
  const auto& issue = _issues[index];
  if (!issue.resolved && issue.attempts < 2) {
    _retry.push_back(index);
  }
}

ryx::Result<void, Fault> Jobs::recover_one()
{
  if (_retry.empty()) {
    return ryx::ok();
  }
  const auto index = _retry.front();
  auto& issue = _issues[index];
  const auto id = issue.job;
  const auto audio = issue.target;
  auto samples = _session.read(audio);
  ++issue.attempts;
  if (!samples || samples->size() != audio.end - audio.begin) {
    std::clog << "recovery WAV read failed job=" << id << '\n';
    _reschedule(index);
    return ryx::ok();
  }
  const auto purpose =
      issue.attempts == 1 ? DecodePurpose::localized : DecodePurpose::greedy_permissive;
  auto decoded = _infer({.samples = *samples, .audio = audio, .purpose = purpose}, id);
  if (!decoded && decoded.error().cause == std::errc::operation_canceled) {
    return ryx::err(decoded.error());
  }
  auto& job = _jobs[id];
  if (decoded && !decoded->failure && usable(decoded->words, _activity(audio).seconds)) {
    if (vad::content_units(text_of(job.words)) == 0) {
      job.words = std::move(decoded->words);
    }
    else {
      insert_passage(job, decoded->words);
    }
    issue.resolved = true;
    _join(id);
    _join(id + 1);
  }
  _reschedule(index);
  job.attempt = std::max(job.attempt, 1 + issue.attempts);
  return _save(id);
}

} // namespace engine::transcription::rolling

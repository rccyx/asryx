#include "engine/transcription/rolling/jobs.hpp"
#include "engine/transcription/rolling/quality.hpp"
#include "engine/transcription/rolling/reconcile.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <limits>
#include <utility>

namespace engine::transcription::rolling {
namespace {

struct Attempt
{
  DecodePurpose purpose;
  std::uint64_t margin;
};

constexpr std::array<Attempt, 5> ATTEMPTS{
    {
     {.purpose = DecodePurpose::localized, .margin = 2 * RATE},
     {.purpose = DecodePurpose::independent, .margin = 4 * RATE},
     {.purpose = DecodePurpose::beam, .margin = 3 * RATE},
     {.purpose = DecodePurpose::beam_permissive, .margin = RATE},
     {.purpose = DecodePurpose::greedy_permissive, .margin = 6 * RATE},
     }
};

Range _context(Range target, std::uint64_t margin)
{
  const auto length = target.end - target.begin;
  margin = length < LIMIT ? std::min(margin, (LIMIT - length) / 2) : 0;
  return {target.begin - std::min(target.begin, margin), target.end + margin};
}

std::string_view _rejection(const Speech& activity, std::span<const Word> local)
{
  if (activity.uncertain || activity.intervals.empty()) {
    return "no reliable VAD evidence";
  }
  const auto text = text_of(local);
  if (vad::content_units(text) == 0) {
    return text.empty() ? "empty target" : "punctuation only";
  }
  if (looping(local)) {
    return "repetition";
  }
  if (vad::looks_suspicious(text, activity.seconds)) {
    return "too little text for detected speech";
  }
  if (low_confidence(local)) {
    return "low confidence";
  }
  return {};
}

std::string_view _check(const Issue& issue, const Speech& activity, std::span<const Word> words)
{
  const auto local = within(words, issue.target);
  if (const auto reason = _rejection(activity, local); !reason.empty()) {
    return reason;
  }
  for (auto interval : activity.intervals) {
    if (interval.end - interval.begin < RATE / 5 && activity.seconds > 1.0) {
      continue;
    }
    interval.begin += issue.target.begin;
    interval.end += issue.target.begin;
    if (!covers(local, interval)) {
      std::clog << "uncovered job=" << issue.job << " samples=" << interval.begin << ".."
                << interval.end << '\n';
      return "uncovered speech";
    }
  }
  return {};
}

bool _reject(std::size_t id, std::string_view reason)
{
  std::clog << "retain previous job=" << id << " reason=" << reason << '\n';
  return false;
}

bool _replace(Job& proposal, std::span<const Word> local, const Issue& issue)
{
  const bool gap = issue.reason == "speech_gap" || issue.reason == "overlap_only";
  if (gap) {
    if (!insert_passage(proposal, local)) {
      return _reject(issue.job, "cannot place new words without losing existing text");
    }
  }
  else {
    // a hallucinated window must not require its replacement to repeat the hallucination
    proposal.words.assign(local.begin(), local.end());
  }
  for (auto& word : proposal.words) {
    word.begin = std::clamp(word.begin, proposal.begin, proposal.end);
    word.end = std::clamp(word.end, word.begin, proposal.end);
  }
  return true;
}

} // namespace

bool Jobs::_repair_boundary(std::size_t id, std::span<const Word> candidate)
{
  const auto& job = _jobs[id];
  if (!_joins[id].disputed) {
    return true;
  }
  auto joined = reconcile({.left = _jobs[id - 1], .right = job}, candidate);
  if (joined.disputed ||
      joined.trim_left + _joins[id - 1].skip_right > _jobs[id - 1].words.size() ||
      (id + 1 < count() && joined.skip_right + _joins[id + 1].trim_left > job.words.size()))
  {
    return _reject(id, joined.disputed ? "ambiguous alignment" : "adjacent join conflict");
  }
  std::clog << "join repaired job=" << id << " trim_left=" << joined.trim_left
            << " skip_right=" << joined.skip_right << " bridge=" << text_of(joined.bridge) << '\n';
  joined.retained_bridge = std::move(_joins[id].retained_bridge);
  _joins[id] = std::move(joined);
  return true;
}

bool Jobs::_repair(const Issue& issue, std::span<const Word> candidate)
{
  const auto id = issue.job;
  auto& job = _jobs[id];
  const auto activity = _activity(issue.target);
  if (const auto reason = _check(issue, activity, candidate); !reason.empty()) {
    return _reject(id, reason);
  }
  if (issue.reason == "boundary") {
    return _repair_boundary(id, candidate);
  }
  Job proposal = job;
  const auto local = within(candidate, {job.begin, job.end});
  if (!_replace(proposal, local, issue))
    return false;
  if (const auto reason = _check(issue, activity, proposal.words); !reason.empty()) {
    return _reject(id, reason);
  }
  if (issue.reason == "overlap_only" && repeats_tail({.left = _jobs[id - 1], .right = proposal})) {
    return _reject(id, "still only overlap");
  }
  if (issue.reason == "speech_gap" &&
      vad::content_units(text_of(proposal.words)) <= vad::content_units(text_of(job.words)))
  {
    return _reject(id, "no new words for gap");
  }
  job.words = std::move(proposal.words);
  std::clog << "updated job=" << id << " text=" << text_of(job.words) << '\n';
  return true;
}

void Jobs::_settle(Issue& issue)
{
  issue.resolved = true;
  issue.candidates.clear();
  if (issue.reason == "boundary") {
    return;
  }
  const auto id = issue.job;
  if (id) {
    _join(id);
  }
  if (id + 1 < count()) {
    _join(id + 1);
  }
}

void Jobs::_reschedule(std::size_t index)
{
  _retry.pop_front();
  const auto& issue = _issues[index];
  if (!issue.resolved && issue.attempts < ATTEMPTS.size())
    _retry.push_back(index);
}

void Jobs::_consider(Issue& issue, Words words)
{
  if (issue.reason == "boundary") {
    if (_repair(issue, words))
      _settle(issue);
    return;
  }
  const auto id = issue.job;
  if (const auto reason = _check(issue, _activity(issue.target), words); !reason.empty()) {
    std::clog << "rejected job=" << id << " attempt=" << issue.attempts << " reason=" << reason
              << '\n';
    return;
  }
  issue.candidates.push_back(std::move(words));
  std::clog << "candidate job=" << id << " attempt=" << issue.attempts
            << " candidate=" << issue.candidates.size() << '\n';
  const auto winner = consensus(issue);
  if (winner) {
    std::clog << "consensus job=" << id << " selected_candidate=" << *winner + 1 << '\n';
    if (_repair(issue, issue.candidates[*winner])) {
      _settle(issue);
    }
  }
  else if (issue.attempts == ATTEMPTS.size()) {
    std::clog << "no consensus job=" << id << " candidates=" << issue.candidates.size() << '\n';
  }
}

ryx::Result<void, Fault> Jobs::recover_one()
{
  if (_retry.empty()) {
    return ryx::ok();
  }
  const auto index = _retry.front();
  auto& issue = _issues[index];
  const auto attempt = ATTEMPTS.at(issue.attempts);
  auto audio = _context(issue.target, attempt.margin);
  audio.end = std::min(audio.end, audio_end());
  const auto id = issue.job;
  std::clog << "recovery job=" << id << " reason=" << issue.reason
            << " attempt=" << issue.attempts + 1 << " target=" << issue.target.begin << ".."
            << issue.target.end << '\n'
            << std::flush;
  auto samples = _session.read(audio);
  if (!samples || samples->size() != audio.end - audio.begin) {
    const auto cause = samples ? std::make_error_code(std::errc::bad_message) : samples.error();
    const Fault fault{.job = id,
                      .begin = audio.begin,
                      .end = audio.end,
                      .cause = cause,
                      .operation = "read recovery WAV"};
    std::clog << "[RecoveryReadFailed] " << describe(fault)
              << " received=" << (samples ? samples->size() : 0) << '\n'
              << std::flush;
    ++issue.attempts;
    _reschedule(index);
    return ryx::ok();
  }
  return _infer({.samples = *samples, .audio = audio, .purpose = attempt.purpose}, id)
      .and_then([&](Hypothesis decoded) -> ryx::Result<void, Fault> {
        ++issue.attempts;
        if (!decoded.failure)
          _consider(issue, std::move(decoded.words));
        _reschedule(index);
        std::clog << "recovery job=" << id << " reason=" << issue.reason
                  << " resolved=" << issue.resolved << " attempt=" << issue.attempts << '\n'
                  << std::flush;
        _jobs[id].attempt = std::max(_jobs[id].attempt, 1 + issue.attempts);
        return _save(id);
      });
}

ryx::Result<void, Fault> Jobs::_apply_batch(const Hypothesis& batch)
{
  if (batch.failure) {
    return ryx::ok();
  }
  if (batch.words.size() == 1 && !batch.words.front().timed &&
      batch.words.front().end - batch.words.front().begin > TARGET)
  {
    _unlocalized_batch = text_of(batch.words);
    return ryx::ok();
  }
  const auto outstanding = _issues.size();
  for (std::size_t i = 0; i < outstanding; ++i) {
    auto& issue = _issues[i];
    if (!issue.recoverable()) {
      continue;
    }
    const auto context = _context(issue.target, 4 * RATE);
    if (_repair(issue, within(batch.words, context))) {
      _settle(issue);
    }
    std::clog << "batch job=" << issue.job << " reason=" << issue.reason
              << " resolved=" << issue.resolved << '\n';
    if (auto saved = _save(issue.job); !saved) {
      return saved;
    }
  }
  return ryx::ok();
}

ryx::Result<void, Fault> Jobs::_fallback()
{
  const Range all{0, audio_end()};
  if (all.end > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
    return ryx::err(Fault{.job = count(),
                          .begin = 0,
                          .end = all.end,
                          .cause = std::make_error_code(std::errc::value_too_large),
                          .operation = "whole WAV exceeds whisper_full input limit"});
  }
  std::vector<float> samples;
  samples.reserve(all.end);
  for (std::uint64_t begin = 0; begin < all.end; begin += LIMIT) {
    const auto end = std::min(all.end, begin + LIMIT);
    auto part = _session.read({.begin = begin, .end = end});
    if (!part || part->size() != end - begin) {
      const auto cause = part ? std::make_error_code(std::errc::bad_message) : part.error();
      return ryx::err(Fault{.job = count(),
                            .begin = begin,
                            .end = end,
                            .cause = cause,
                            .operation = "read batch WAV"});
    }
    samples.insert(samples.end(), part->begin(), part->end());
  }
  return _infer({.samples = samples, .audio = all, .purpose = DecodePurpose::batch}, count())
      .and_then([this](const Hypothesis& batch) { return _apply_batch(batch); });
}

} // namespace engine::transcription::rolling

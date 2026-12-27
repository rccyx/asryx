#include "engine/transcription/rolling/jobs.hpp"
#include "engine/transcription/rolling/quality.hpp"
#include "engine/transcription/rolling/reconcile.hpp"

#include <algorithm>
#include <array>
#include <iostream>
#include <iterator>
#include <numeric>
#include <utility>

namespace engine::transcription::rolling {
namespace {

struct Attempt
{
  DecodePurpose purpose;
  std::uint64_t before;
};

// the same audio and settings give the same text, so each attempt changes one
constexpr std::array<Attempt, 3> ATTEMPTS{
    {
     {.purpose = DecodePurpose::localized, .before = 2 * RATE},
     {.purpose = DecodePurpose::beam, .before = 0},
     {.purpose = DecodePurpose::split, .before = 0},
     }
};
constexpr double QUIET_HALF = 0.3;

Words _within(Words words, Range target)
{
  if (std::ranges::any_of(words, [](const Word& word) { return !word.timed; })) {
    return {};
  }
  std::erase_if(words, [target](const Word& word) {
    const auto middle = std::midpoint(word.begin, word.end);
    return middle < target.begin || middle >= target.end;
  });
  for (auto& word : words) {
    word.begin = std::max(word.begin, target.begin);
    word.end = std::min(word.end, target.end);
  }
  return words;
}

} // namespace

std::vector<Range> Jobs::_halves(Range target) const
{
  const auto length = target.end - target.begin;
  const auto spoken = _activity(target).intervals;
  auto cut = std::midpoint(target.begin, target.end);
  std::uint64_t widest = 0;
  for (std::size_t i = 1; i < spoken.size(); ++i) {
    const auto quiet = spoken[i].begin - spoken[i - 1].end;
    const auto middle = std::midpoint(spoken[i - 1].end, spoken[i].begin);
    if (quiet > widest && middle >= length / 4 && middle <= length - (length / 4)) {
      widest = quiet;
      cut = target.begin + middle;
    }
  }
  std::vector<Range> halves{
      {target.begin, cut       },
      {cut,          target.end}
  };
  std::erase_if(halves, [this](Range half) {
    const auto speech = _activity(half);
    return !speech.uncertain && speech.seconds < QUIET_HALF;
  });
  return halves;
}

ryx::Result<Words, Fault> Jobs::_listen(const DecodeInput& input, const Issue& issue) const
{
  auto decoded = _infer(input, issue.job);
  if (!decoded && decoded.error().cause == std::errc::operation_canceled) {
    return ryx::err(decoded.error());
  }
  if (!decoded || decoded->failure) {
    return ryx::ok(Words{});
  }
  return ryx::ok(input.audio.begin >= issue.target.begin
                     ? std::move(decoded->words)
                     : _within(std::move(decoded->words), issue.target));
}

void Jobs::_settle(std::size_t index)
{
  const auto& issue = _issues[index];
  if (issue.resolved) {
    return;
  }
  if (issue.attempts < ATTEMPTS.size()) {
    _retry.push_back(index);
    return;
  }
  auto& job = _jobs[issue.job];
  if (issue.reason == "speech_gap" || worth_keeping(job.words, job.speech)) {
    return;
  }
  std::clog << "dropped after retries job=" << issue.job << " text=" << text_of(job.words) << '\n';
  job.words.clear();
  _join(issue.job);
  _join(issue.job + 1);
}

void Jobs::_accept(Issue& issue, Words words)
{
  auto& job = _jobs[issue.job];
  if (issue.reason == "speech_gap") {
    insert_passage(job, words);
  }
  else {
    job.words = std::move(words);
  }
  issue.resolved = true;
  _join(issue.job);
  _join(issue.job + 1);
}

ryx::Result<Retake, Fault> Jobs::_retake(const DecodeInput& input, const Issue& issue) const
{
  const bool split = input.purpose == DecodePurpose::split;
  Retake retake;
  for (const auto& part : split ? _halves(input.audio) : std::vector{input.audio}) {
    const auto pcm = input.samples.subspan(part.begin - input.audio.begin, part.end - part.begin);
    auto heard = _listen({.samples = pcm, .audio = part, .purpose = input.purpose}, issue);
    if (!heard) {
      return ryx::err(heard.error());
    }
    if (split && hallucinated(*heard, _activity(part).seconds)) {
      retake.clean = false;
      continue;
    }
    std::ranges::move(*heard, std::back_inserter(retake.words));
  }
  return ryx::ok(std::move(retake));
}

void Jobs::_judge(Issue& issue, Retake& retake)
{
  if (retake.clean && !hallucinated(retake.words, _activity(issue.target).seconds)) {
    _accept(issue, std::move(retake.words));
  }
  else if (issue.reason != "speech_gap" && improves(retake.words, _jobs[issue.job])) {
    _jobs[issue.job].words = std::move(retake.words);
    _join(issue.job);
    _join(issue.job + 1);
  }
}

ryx::Result<void, Fault> Jobs::_attempt(Issue& issue)
{
  const auto target = issue.target;
  const auto& attempt = ATTEMPTS[issue.attempts++];
  const Range audio{target.begin - std::min(target.begin, attempt.before), target.end};
  const auto samples = _session.read(audio);
  if (!samples || samples->size() != audio.end - audio.begin) {
    std::clog << "recovery WAV read failed job=" << issue.job << '\n';
    return ryx::ok();
  }
  return _retake({.samples = *samples, .audio = audio, .purpose = attempt.purpose}, issue)
      .transform([&](Retake retake) { _judge(issue, retake); });
}

ryx::Result<void, Fault> Jobs::recover_one()
{
  if (_retry.empty()) {
    return ryx::ok();
  }
  const auto index = _retry.front();
  _retry.pop_front();
  auto& issue = _issues[index];
  return _attempt(issue).and_then([&] {
    _settle(index);
    auto& job = _jobs[issue.job];
    job.attempt = std::max(job.attempt, 1 + issue.attempts);
    return _save(issue.job);
  });
}

} // namespace engine::transcription::rolling

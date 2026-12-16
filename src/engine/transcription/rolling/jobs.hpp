#ifndef ASRYX_ROLLING_JOBS_HPP
#define ASRYX_ROLLING_JOBS_HPP

#include "engine/transcription/rolling/rolling.hpp"

#include <deque>
#include <string_view>

namespace engine::transcription::rolling {

struct Job
{
  std::uint64_t id = 0;
  std::uint64_t begin = 0;
  std::uint64_t end = 0;
  unsigned attempt = 0;
  CoverageState state = CoverageState::unresolved;
  Words words{};
  Speech speech{.end = 0, .seconds = 0.0};
};

struct Fault
{
  std::uint64_t job;
  std::uint64_t begin;
  std::uint64_t end;
  std::error_code cause;
  std::string_view operation = "capture";
};

std::string describe(const Fault& fault);

struct Issue
{
  std::size_t job;
  Range target;
  std::string_view reason;
  unsigned attempts = 0;
  bool resolved = false;
  std::vector<Words> candidates{};

  [[nodiscard]] bool recoverable() const
  {
    return !resolved && reason != "vad_disagreement" && reason != "vad_unavailable";
  }
};

struct Join
{
  std::size_t trim_left = 0;
  std::size_t skip_right = 0;
  Words bridge{};
  Words retained_bridge{};
  bool disputed = false;
};

using ReadAudio = std::function<ryx::Result<std::vector<float>, std::error_code>(Range)>;
using SaveJob = std::function<ryx::Result<void, std::error_code>(const Job&)>;
using Emit = std::function<ryx::Result<void, std::error_code>(std::string_view)>;

struct Session
{
  Decode decode;
  Inspect inspect;
  ReadAudio read;
  SaveJob save;
};

class Jobs final
{
private:
  Session _session;
  std::vector<float> _audio;
  std::vector<Range> _speech;
  std::vector<Range> _unknown;
  std::vector<Job> _jobs;
  std::vector<Join> _joins;
  std::string _unlocalized_batch;
  std::deque<Issue> _issues;
  std::deque<std::size_t> _retry;
  std::uint64_t _base = 0;
  std::uint64_t _inspected = 0;
  bool _finished = false;

public:
  explicit Jobs(Session session);
  ryx::Result<void, Fault> append(std::span<const float> samples);
  ryx::Result<void, Fault> recover_one();
  ryx::Result<void, Fault> seal_tail();
  ryx::Result<bool, Fault> assemble(const Emit& emit);
  [[nodiscard]] std::string transcript() const;
  [[nodiscard]] std::string unresolved() const;
  [[nodiscard]] bool review_only() const;
  [[nodiscard]] bool pending() const
  {
    return !_retry.empty();
  }
  [[nodiscard]] std::uint64_t audio_end() const
  {
    return _base + _audio.size();
  }
  [[nodiscard]] std::size_t count() const
  {
    return _jobs.size();
  }
  [[nodiscard]] std::uint64_t until_primary() const
  {
    return TARGET - _audio.size();
  }

private:
  void _inspect(bool final);
  Speech _activity(Range audio) const;
  ryx::Result<void, Fault> _seal();
  ryx::Result<Hypothesis, Fault> _infer(DecodeInput input, std::size_t id) const;
  ryx::Result<void, Fault> _save(std::size_t id);
  void _queue(const Issue& issue);
  void _join(std::size_t id);
  bool _repair_boundary(std::size_t id, std::span<const Word> candidate);
  void _reschedule(std::size_t index);
  void _consider(Issue& issue, Words words);
  ryx::Result<void, Fault> _apply_batch(const Hypothesis& batch);
  bool _repair(const Issue& issue, std::span<const Word> candidate);
  void _settle(Issue& issue);
  bool _needs_fallback() const;
  ryx::Result<void, Fault> _fallback();
};

} // namespace engine::transcription::rolling
#endif

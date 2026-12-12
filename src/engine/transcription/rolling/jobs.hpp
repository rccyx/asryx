#ifndef ASRYX_ROLLING_JOBS_HPP
#define ASRYX_ROLLING_JOBS_HPP

#include "engine/transcription/rolling/rolling.hpp"

#include <filesystem>
#include <optional>
#include <string>

namespace engine::transcription::rolling {

struct Job
{
  std::uint64_t id;
  std::uint64_t begin;
  std::uint64_t end;
  unsigned attempt = 0;
  CoverageState state = CoverageState::unresolved;
  std::vector<Word> words{};
  Speech speech{.end = 0, .seconds = 0.0};
};

// where in the recording a rolling step failed, and the cause underneath it
struct Fault
{
  std::uint64_t job;
  std::uint64_t begin;
  std::uint64_t end;
  std::error_code cause;
};

// "job 3, samples 48000 to 96000: <cause>", for the failure report
std::string describe(const Fault& fault);

using ReadAudio =
    std::function<ryx::Result<std::vector<float>, std::error_code>(std::uint64_t, std::uint64_t)>;
using SaveJob = std::function<ryx::Result<void, std::error_code>(const Job&)>;
using LoadJob = std::function<ryx::Result<Job, std::error_code>(std::uint64_t)>;
using Emit = std::function<ryx::Result<void, std::error_code>(std::string_view)>;


class Jobs final
{
public:
  Jobs(Decode decode, Inspect inspect, Prepare prepare, ReadAudio read, SaveJob save, LoadJob load);
  ryx::Result<void, Fault> append(std::span<const float> samples);
  ryx::Result<void, Fault> recover_one();
  ryx::Result<void, Fault> seal_tail();
  // true when every job resolved
  ryx::Result<bool, Fault> assemble(const Emit& emit);
  [[nodiscard]] bool pending() const
  {
    return !_retry.empty();
  }
  [[nodiscard]] std::uint64_t audio_end() const
  {
    return _base + _audio.size();
  }
  [[nodiscard]] std::uint64_t count() const
  {
    return _count;
  }

private:
  Decode _decode;
  Inspect _inspect;
  Prepare _prepare;
  ReadAudio _read;
  SaveJob _save;
  LoadJob _load;
  std::vector<float> _audio;
  std::vector<std::int32_t> _prompt;
  std::vector<std::int32_t> _history;
  std::deque<std::uint64_t> _retry;
  std::uint64_t _base = 0;
  std::uint64_t _count = 0;
  std::uint64_t _last_end = 0;
  std::uint64_t _next_check = TARGET;
  bool _finished = false;
  bool _prepared = false;
  ryx::Result<void, Fault> _seal(const Speech& speech, bool final);
  ryx::Result<std::vector<Word>, std::error_code>
  _infer(std::span<const float> audio, const Speech& speech, DecodePurpose purpose);
  ryx::Result<void, std::error_code> _attempt(Job& job, std::span<const float> audio,
                                              const Speech& speech);
};

} // namespace engine::transcription::rolling
#endif

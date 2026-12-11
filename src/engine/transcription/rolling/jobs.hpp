#ifndef ASRYX_ROLLING_JOBS_HPP
#define ASRYX_ROLLING_JOBS_HPP

#include "engine/transcription/rolling/rolling.hpp"

#include <filesystem>
#include <optional>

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

using ReadAudio = std::function<yx::Result<std::vector<float>>(std::uint64_t, std::uint64_t)>;
using SaveJob = std::function<yx::Result<void>(const Job&)>;
using LoadJob = std::function<yx::Result<Job>(std::uint64_t)>;
using Emit = std::function<yx::Result<void>(std::string_view)>;

// The recorder owns the PCM. Jobs retain offsets, never copies of a long recording.
class Jobs final
{
public:
  Jobs(Decode decode, Inspect inspect, Prepare prepare, ReadAudio read, SaveJob save, LoadJob load);
  yx::Result<void> append(std::span<const float> samples);
  yx::Result<void> recover_one();
  yx::Result<void> seal_tail();
  yx::Result<bool> assemble(const Emit& emit);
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
  yx::Result<void> _seal(const Speech& speech, bool final);
  yx::Result<std::vector<Word>> _infer(std::span<const float> audio, const Speech& speech,
                                       DecodePurpose purpose);
  yx::Result<void> _attempt(Job& job, std::span<const float> audio, const Speech& speech);
};

} // namespace engine::transcription::rolling
#endif

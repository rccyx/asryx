#include "engine/transcription/rolling/jobs.hpp"
#include "engine/transcription/rolling/quality.hpp"
#include "engine/transcription/rolling/reconcile.hpp"

#include <algorithm>
#include <numeric>
#include <utility>

namespace engine::transcription::rolling {

yx::Result<bool> Jobs::assemble(const Emit& emit)
{
  if (!_finished || pending()) {
    return yx::fail(yx::ErrorCode::transcription, "rolling jobs are still pending");
  }
  bool complete = true;
  std::vector<Word> tail;
  std::uint64_t previous_end = 0;
  std::uint64_t previous_begin = 0;
  for (std::uint64_t id = 0; id < _count; ++id) {
    YX_TRY(job, _load(id));
    if (job.id != id || job.begin > previous_end || job.end <= previous_end ||
        (id != 0 && job.begin <= previous_begin) || job.end > audio_end())
    {
      return yx::fail(yx::ErrorCode::transcription, "invalid rolling job extent");
    }
    complete = complete && job.state != CoverageState::unresolved;
    // Retain the whole preceding window until the next result is available.
    // This permits late recovery and avoids committing words before a seam.
    auto merged = reconcile(tail, job.words, std::midpoint(job.begin, previous_end), previous_end);
    if (merged.unresolved || merged.unverified_extent) {
      const auto begin = job.begin > 2 * RATE ? job.begin - 2 * RATE : 0;
      const auto end = std::min(job.end, previous_end + 2 * RATE);
      if (end > begin) {
        YX_TRY(audio, _read(begin, end));
        YX_TRY(speech, _inspect(audio));
        if (speech.end != 0 || speech.uncertain) {
          YX_TRY(replay, _infer(audio, speech, DecodePurpose::seam));
          if (recovery::_valid(replay, speech, audio.size())) {
            recovery::_offset(replay, begin);
            merged = reconcile(tail, job.words, std::midpoint(job.begin, previous_end),
                               previous_end, replay);
          }
        }
      }
    }
    complete = complete && !merged.unresolved && !merged.unverified_extent;
    // Future windows begin at or after job.end - OVERLAP. Keep a guard for
    // timestamp drift rather than committing the boundary prematurely.
    const auto guard = OVERLAP + 2 * RATE;
    const auto cutoff = job.end > guard ? job.end - guard : 0;
    const auto split = std::find_if(merged.words.begin(), merged.words.end(),
                                    [&](const Word& word) { return word.end > cutoff; });
    const auto prefix = std::span<const Word>(merged.words)
                            .first(static_cast<std::size_t>(split - merged.words.begin()));
    YX_TRY(emit(recovery::_text(prefix)));
    tail.assign(std::make_move_iterator(split), std::make_move_iterator(merged.words.end()));
    previous_begin = job.begin;
    previous_end = job.end;
  }
  if (previous_end != audio_end()) {
    return yx::fail(yx::ErrorCode::transcription, "rolling job coverage mismatch");
  }
  YX_TRY(emit(recovery::_text(tail)));
  return yx::ok(complete);
}

} // namespace engine::transcription::rolling

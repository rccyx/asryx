#include "engine/transcription/rolling/jobs.hpp"
#include "engine/transcription/rolling/quality.hpp"
#include "engine/transcription/rolling/reconcile.hpp"

#include <algorithm>
#include <numeric>
#include <system_error>

namespace engine::transcription::rolling {

namespace {

// job records come back from disk, so a broken sequence is corrupt data, not a bug here
bool _extends(const Job& job, std::uint64_t id, std::uint64_t previous_begin,
              std::uint64_t previous_end, std::uint64_t audio_end)
{
  return job.id == id && job.begin <= previous_end && job.end > previous_end &&
         (id == 0 || job.begin > previous_begin) && job.end <= audio_end;
}

} // namespace

ryx::Result<bool, Fault> Jobs::assemble(const Emit& emit)
{
  // a job still pending means its words aren't known yet, so the transcript can't be built
  if (!_finished || pending()) {
    return ryx::err(Fault{.job = _count,
                          .begin = _base,
                          .end = _base + _audio.size(),
                          .cause = std::make_error_code(std::errc::operation_in_progress)});
  }
  bool complete = true;
  std::vector<Word> tail;
  std::uint64_t previous_end = 0;
  std::uint64_t previous_begin = 0;
  for (std::uint64_t id = 0; id < _count; ++id) {
    auto loaded = _load(id);
    if (!loaded) {
      return ryx::err(
          Fault{.job = id, .begin = previous_end, .end = previous_end, .cause = loaded.error()});
    }
    const Job& job = *loaded;
    const auto fault = [&job](std::error_code cause) {
      return Fault{.job = job.id, .begin = job.begin, .end = job.end, .cause = cause};
    };
    if (!_extends(job, id, previous_begin, previous_end, audio_end())) {
      return ryx::err(fault(std::make_error_code(std::errc::bad_message)));
    }
    complete = complete && job.state != CoverageState::unresolved;
    // Retain the whole preceding window until the next result is available.
    // This permits late recovery and avoids committing words before a seam.
    auto merged = reconcile(tail, job.words, std::midpoint(job.begin, previous_end), previous_end);
    if (merged.unresolved || merged.unverified_extent) {
      const auto begin = job.begin > (2 * RATE) ? job.begin - (2 * RATE) : 0;
      const auto end = std::min(job.end, previous_end + (2 * RATE));
      if (end > begin) {
        auto audio = _read(begin, end);
        if (!audio) {
          return ryx::err(fault(audio.error()));
        }
        const auto speech = _inspect(*audio);
        if (speech.end != 0 || speech.uncertain) {
          auto replay = _infer(*audio, speech, DecodePurpose::seam);
          if (!replay) {
            return ryx::err(fault(replay.error()));
          }
          if (recovery::_valid(*replay, speech, audio->size())) {
            recovery::_offset(*replay, begin);
            merged = reconcile(tail, job.words, std::midpoint(job.begin, previous_end),
                               previous_end, *replay);
          }
        }
      }
    }
    complete = complete && !merged.unresolved && !merged.unverified_extent;
    // Future windows begin at or after job.end - OVERLAP. Keep a guard for
    // timestamp drift rather than committing the boundary prematurely.
    const auto guard = OVERLAP + (2 * RATE);
    const auto cutoff = job.end > guard ? job.end - guard : 0;
    const auto split = std::find_if(merged.words.begin(), merged.words.end(),
                                    [&](const Word& word) { return word.end > cutoff; });
    const auto prefix = std::span<const Word>(merged.words)
                            .first(static_cast<std::size_t>(split - merged.words.begin()));
    if (auto emitted = emit(recovery::_text(prefix)); !emitted) {
      return ryx::err(fault(emitted.error()));
    }
    tail.assign(std::make_move_iterator(split), std::make_move_iterator(merged.words.end()));
    previous_begin = job.begin;
    previous_end = job.end;
  }
  // the stored jobs must cover every sample the queue saw
  if (previous_end != audio_end()) {
    return ryx::err(Fault{.job = _count,
                          .begin = previous_end,
                          .end = audio_end(),
                          .cause = std::make_error_code(std::errc::bad_message)});
  }
  return emit(recovery::_text(tail))
      .transform([complete] { return complete; })
      .transform_error([this, previous_end](std::error_code cause) {
        return Fault{.job = _count, .begin = previous_end, .end = audio_end(), .cause = cause};
      });
}

} // namespace engine::transcription::rolling

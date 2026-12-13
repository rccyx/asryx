#ifndef ASRYX_ENGINE_TRANSCRIPTION_ROLLING_RECONCILE_HPP
#define ASRYX_ENGINE_TRANSCRIPTION_ROLLING_RECONCILE_HPP

#include "engine/transcription/rolling/jobs.hpp"

namespace engine::transcription::rolling {

struct Boundary
{
  const Job& left;
  const Job& right;
};

Join reconcile(Boundary boundary, std::span<const Word> replay = {});
bool insert_passage(Job& job, std::span<const Word> passage);
bool repeats_tail(Boundary boundary);

} // namespace engine::transcription::rolling
#endif

#ifndef ASRYX_ENGINE_TRANSCRIPTION_ROLLING_RECONCILE_HPP
#define ASRYX_ENGINE_TRANSCRIPTION_ROLLING_RECONCILE_HPP

#include "engine/transcription/rolling/rolling.hpp"

namespace engine::transcription::rolling {

struct Reconciliation
{
  std::vector<Word> words;
  bool ambiguous = false;
  bool unresolved = false;
  bool unverified_extent = false;
};

Reconciliation reconcile(std::span<const Word> previous, std::span<const Word> current,
                         std::uint64_t middle, std::uint64_t previous_end,
                         std::span<const Word> replay = {});

bool has_new_words(std::span<const Word> previous, std::span<const Word> current,
                   std::uint64_t previous_end);

} // namespace engine::transcription::rolling

#endif

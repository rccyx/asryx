#ifndef ASRYX_ROLLING_QUALITY_HPP
#define ASRYX_ROLLING_QUALITY_HPP
#include "engine/transcription/rolling/jobs.hpp"

namespace engine::transcription::rolling {

std::string text_of(std::span<const Word> words);
bool usable(std::span<const Word> words, double seconds);
std::vector<Issue> inspect_text(const Job& job, const Hypothesis& decoded);

} // namespace engine::transcription::rolling
#endif

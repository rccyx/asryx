#ifndef ASRYX_ROLLING_QUALITY_HPP
#define ASRYX_ROLLING_QUALITY_HPP
#include "engine/transcription/rolling/jobs.hpp"

namespace engine::transcription::rolling {

std::string word_key(const Word& word);
std::optional<std::size_t> consensus(const Issue& issue);
std::string text_of(std::span<const Word> words);
std::vector<Issue> inspect_text(const Job& job, const Hypothesis& decoded);
bool covers(std::span<const Word> words, Range target);
bool low_confidence(std::span<const Word> words);
bool looping(std::span<const Word> words);
std::span<const Word> within(std::span<const Word> words, Range range);

} // namespace engine::transcription::rolling
#endif

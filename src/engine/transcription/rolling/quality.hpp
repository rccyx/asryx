#ifndef ASRYX_ROLLING_QUALITY_HPP
#define ASRYX_ROLLING_QUALITY_HPP
#include "engine/transcription/rolling/jobs.hpp"

#include <string>
#include <string_view>

namespace engine::transcription::rolling {

std::string text_of(std::span<const Word> words);
bool hallucinated(std::span<const Word> words, double seconds);
// letters and digits only, since whisper punctuates the same words differently each time
std::string plain(std::string_view text);
bool worth_keeping(std::span<const Word> words, const Speech& speech);
bool improves(std::span<const Word> attempt, const Job& job);
// confident text stays even in silence, VAD can miss quiet speech
void clear_silence(const Job& job, Hypothesis& decoded);
std::vector<Issue> inspect_text(const Job& job, const Hypothesis& decoded);

} // namespace engine::transcription::rolling
#endif

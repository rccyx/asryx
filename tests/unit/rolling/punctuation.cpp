#include "engine/transcription/vad/speech.hpp"

#include <libassert/assert.hpp>

namespace {

void multilingual_punctuation_is_not_speech()
{
  namespace vad = engine::transcription::vad;
  ASSERT(vad::content_units("……。،؛") == 0);
  ASSERT(vad::content_units("yes") == 1);
  ASSERT(vad::content_units("مرحبا") > 0);
  ASSERT(vad::looks_suspicious(",", 0.2));
  ASSERT(!vad::retry_is_better(",", "hello", 30));
}

} // namespace

int main()
{
  multilingual_punctuation_is_not_speech();
}

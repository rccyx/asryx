#include "engine/transcription/vad/speech.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
// newlocale and iswalnum_l are POSIX, only the C headers declare them
#include <locale.h> // NOLINT(hicpp-deprecated-headers,modernize-deprecated-headers)
#include <wctype.h> // NOLINT(hicpp-deprecated-headers,modernize-deprecated-headers)

namespace engine::transcription::vad {

std::size_t content_units(std::string_view text)
{
  // Linux supplies this locale independently of the user's LC_CTYPE.
  static const locale_t locale = newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
  std::size_t count = 0;
  bool in_ascii_word = false;
  for (std::size_t i = 0; i < text.size();) {
    const auto first = static_cast<unsigned char>(text[i++]);
    std::uint32_t cp = first;
    unsigned int extra = 0;
    if (first >= 0xC2U && first <= 0xDFU) {
      cp = first & 0x1FU;
      extra = 1;
    }
    else if (first >= 0xE0U && first <= 0xEFU) {
      cp = first & 0x0FU;
      extra = 2;
    }
    else if (first >= 0xF0U && first <= 0xF4U) {
      cp = first & 0x07U;
      extra = 3;
    }
    else if (first >= 0x80U) {
      in_ascii_word = false;
      continue;
    }
    bool valid = true;
    for (unsigned int j = 0; j < extra; ++j) {
      if (i == text.size() || (static_cast<unsigned char>(text[i]) & 0xC0U) != 0x80U) {
        valid = false;
        break;
      }
      cp = (cp << 6U) | (static_cast<unsigned char>(text[i++]) & 0x3FU);
    }
    if (!valid || (extra == 2 && cp < 0x800U) || (extra == 3 && cp < 0x10000U) ||
        (cp >= 0xD800U && cp <= 0xDFFFU) || cp > 0x10FFFFU)
    {
      in_ascii_word = false;
      continue;
    }
    const bool ascii = cp < 0x80U;
    const bool alnum =
        ascii ? ((cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z'))
              : locale != nullptr && iswalnum_l(static_cast<wint_t>(cp), locale) != 0;
    if (alnum && (!ascii || !in_ascii_word)) {
      ++count;
    }
    in_ascii_word = ascii && alnum;
  }
  return count;
}

bool looks_suspicious(const std::string& text, double vad_speech_s)
{
  const auto units = content_units(text);
  if (units == 0) {
    return vad_speech_s > 0.0 || !text.empty();
  }
  return !std::isfinite(vad_speech_s) ||
         static_cast<double>(units) < std::max(1.0, std::floor(vad_speech_s / 3.0));
}

bool retry_is_better(const std::string& primary, const std::string& retry, double vad_speech_s)
{
  return looks_suspicious(primary, vad_speech_s) && content_units(retry) != 0 &&
         !looks_suspicious(retry, vad_speech_s);
}

} // namespace engine::transcription::vad

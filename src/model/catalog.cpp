#include "model/model.hpp"
#include "model/quantization/artifact.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <system_error>
#include <vector>

namespace model {

const std::vector<std::string>& get_supported_models()
{
  static const std::vector<std::string> models = {
      "tiny.en", "tiny",     "base.en",  "base",     "small.en",       "small", "medium.en",
      "medium",  "large-v1", "large-v2", "large-v3", "large-v3-turbo", "large"};
  return models;
}

std::uintmax_t full_model_bytes(const std::string& name)
{
  // the sizes huggingface publishes for ggerganov/whisper.cpp
  static const std::map<std::string, std::uintmax_t> bytes = {
      {"tiny.en",        77'704'715   },
      {"tiny",           77'691'713   },
      {"base.en",        147'964'211  },
      {"base",           147'951'465  },
      {"small.en",       487'614'201  },
      {"small",          487'601'967  },
      {"medium.en",      1'533'774'781},
      {"medium",         1'533'763'059},
      {"large-v1",       3'094'623'691},
      {"large-v2",       3'094'623'691},
      {"large-v3",       3'095'033'483},
      {"large-v3-turbo", 1'624'555'275},
      {"large",          3'094'623'691}
  };
  const auto found = bytes.find(name);
  return found == bytes.end() ? 1 : found->second;
}

bool is_complete_model(const std::filesystem::path& path, const std::string& name)
{
  std::error_code error;
  const auto size = std::filesystem::file_size(path, error);
  if (error) {
    return false;
  }
  if (const auto quantized = artifact::parse_quantized_model(name)) {
    // q2_k is the smallest at about a sixth, so under an eighth means a cut short source
    return size >= full_model_bytes(quantized->family) / 8;
  }
  return size >= full_model_bytes(name);
}

const std::vector<std::string>& get_supported_quant_types()
{
  return artifact::supported_quant_types();
}

const std::vector<std::string>& get_supported_languages()
{
  static const std::vector<std::string> languages = {
      "en", "zh", "de", "es",  "ru", "ko", "fr", "ja", "pt", "tr", "pl", "ca", "nl", "ar", "sv",
      "it", "id", "hi", "fi",  "vi", "he", "uk", "el", "ms", "cs", "ro", "da", "hu", "ta", "no",
      "th", "ur", "hr", "bg",  "lt", "la", "mi", "ml", "cy", "sk", "te", "fa", "lv", "bn", "sr",
      "az", "sl", "kn", "et",  "mk", "br", "eu", "is", "hy", "ne", "mn", "bs", "kk", "sq", "sw",
      "gl", "mr", "pa", "si",  "km", "sn", "yo", "so", "af", "oc", "ka", "be", "tg", "sd", "gu",
      "am", "yi", "lo", "uz",  "fo", "ht", "ps", "tk", "nn", "mt", "sa", "lb", "my", "bo", "tl",
      "mg", "as", "tt", "haw", "ln", "ha", "ba", "jw", "su", "yue"};
  return languages;
}

} // namespace model

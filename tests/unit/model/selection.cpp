#include "config/config.hpp"
#include "harness/home.hpp"
#include "harness/outcome.hpp"
#include "model/commands.hpp"
#include "model/tools.hpp"

#include <libassert/assert.hpp>

namespace {

using harness::tag_from;

void missing_model_cannot_be_used()
{
  const harness::TemporaryHome home;
  ASSERT(tag_from(model::use_model("base.en")) == "ModelNotInstalled");
}

void installed_model_becomes_active()
{
  const harness::TemporaryHome home;
  model_test::place_model("base");
  ASSERT(tag_from(model::use_model("base")).empty());
  const auto cfg = config::load_config();
  ASSERT(cfg);
  ASSERT(cfg->model == "base");
}

void unknown_language_is_not_saved()
{
  const harness::TemporaryHome home;
  ASSERT(tag_from(model::use_language("jrnfejfef")) == "LanguageUnsupported");
  const auto cfg = config::load_config();
  ASSERT(cfg);
  ASSERT(cfg->language == "auto");
}

void english_only_model_refuses_other_languages()
{
  const harness::TemporaryHome home;
  ASSERT(tag_from(model::use_language("fr")) == "LanguageNeedsMultilingual");
  const auto cfg = config::load_config();
  ASSERT(cfg);
  ASSERT(cfg->language == "auto");
}

void multilingual_model_accepts_other_languages()
{
  const harness::TemporaryHome home;
  model_test::place_model("base");
  ASSERT(tag_from(model::use_model("base")).empty());
  ASSERT(tag_from(model::use_language("fr")).empty());
  ASSERT(model::transcription_language(config::load_config().value()) == "fr");
}

void quantized_english_only_model_refuses_the_saved_language()
{
  const harness::TemporaryHome home;
  model_test::place_model("base");
  model_test::place_model("base.en-q5_1");
  ASSERT(tag_from(model::use_model("base")).empty());
  ASSERT(tag_from(model::use_language("fr")).empty());
  ASSERT(tag_from(model::use_model("base.en-q5_1")) == "LanguageNeedsMultilingual");
  const auto cfg = config::load_config();
  ASSERT(cfg);
  ASSERT(cfg->model == "base");
}

} // namespace

int main()
{
  missing_model_cannot_be_used();
  installed_model_becomes_active();
  unknown_language_is_not_saved();
  english_only_model_refuses_other_languages();
  multilingual_model_accepts_other_languages();
  quantized_english_only_model_refuses_the_saved_language();
}

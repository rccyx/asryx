#include "config/config.hpp"

#include "harness/home.hpp"

#include <libassert/assert.hpp>

namespace {

void missing_file_gives_the_defaults()
{
  const harness::TemporaryHome home;
  const auto loaded = config::load_config().value();
  ASSERT(loaded.model == "base.en");
  ASSERT(loaded.language == "auto");
  ASSERT(loaded.pipe_to.empty());
  ASSERT(loaded.prompt.empty());
}

void saved_settings_survive_a_reload()
{
  const harness::TemporaryHome home;
  config::Config saved;
  saved.model = "small.en";
  saved.pipe_to = "tee -a ~/a=b.txt | wc -l";
  saved.prompt = "Project Atlas, Kubernetes, PostgreSQL, OAuth";
  ASSERT(config::save_config(saved));

  const auto loaded = config::load_config().value();
  ASSERT(loaded.model == saved.model);
  ASSERT(loaded.pipe_to == saved.pipe_to);
  ASSERT(loaded.prompt == saved.prompt);
}

} // namespace

int main()
{
  missing_file_gives_the_defaults();
  saved_settings_survive_a_reload();
}

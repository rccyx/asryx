#include "harness/home.hpp"
#include "harness/outcome.hpp"
#include "model/commands.hpp"
#include "model/tools.hpp"

#include <libassert/assert.hpp>

namespace {

using harness::outcome_of;
using harness::tag_from;

void active_model_is_kept()
{
  const harness::TemporaryHome home;
  model_test::place_model("base.en");
  ASSERT(tag_from(model::uninstall_model("base.en")) == "ModelActive");
  ASSERT(model::is_model_installed("base.en"));
}

void quantized_model_leaves_its_source_installed()
{
  const harness::TemporaryHome home;
  model_test::place_model("base");
  model_test::place_model("base-q5_0");
  const auto removed = outcome_of(model::uninstall_model("base-q5_0"));
  ASSERT(removed && *removed);
  ASSERT(!model::is_model_installed("base-q5_0"));
  ASSERT(model::is_model_installed("base"));
}

void absent_model_is_not_a_failure()
{
  const harness::TemporaryHome home;
  const auto removed = outcome_of(model::uninstall_model("base"));
  ASSERT(removed && !*removed);
}

void unknown_model_is_refused()
{
  const harness::TemporaryHome home;
  ASSERT(tag_from(model::uninstall_model("not-a-model")) == "ModelUnsupported");
}

} // namespace

int main()
{
  active_model_is_kept();
  quantized_model_leaves_its_source_installed();
  absent_model_is_not_a_failure();
  unknown_model_is_refused();
}

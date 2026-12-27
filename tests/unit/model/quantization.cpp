#include "harness/home.hpp"
#include "harness/outcome.hpp"
#include "model/commands.hpp"
#include "model/tools.hpp"

#include <filesystem>
#include <libassert/assert.hpp>

namespace {

using harness::tag_from;

constexpr auto COPY = R"(cp "$1" "$2")";

bool staged_file_exists()
{
  const auto dir = model::get_model_path("base").parent_path();
  return std::filesystem::exists(dir / ".ggml-base-q5_0.bin.tmp");
}

void unknown_quant_is_refused()
{
  const harness::TemporaryHome home;
  ASSERT(tag_from(model::quantize_model("base", "8")) == "QuantUnsupported");
}

void missing_source_model_is_refused()
{
  const harness::TemporaryHome home;
  ASSERT(tag_from(model::quantize_model("small", "q5_0")) == "ModelNotInstalled");
}

void missing_quantizer_is_reported()
{
  const harness::TemporaryHome home;
  model_test::place_model("base");
  ASSERT(tag_from(model::quantize_model("base", "q5_0")) == "QuantizerMissing");
}

void failed_quantizer_leaves_nothing_behind()
{
  const harness::TemporaryHome home;
  model_test::place_model("base");
  model_test::place_quantizer(R"(echo partial > "$2"; exit 17)");
  ASSERT(tag_from(model::quantize_model("base", "q5_0")) == "QuantizeRejected");
  ASSERT(!model::is_model_installed("base-q5_0"));
  ASSERT(!staged_file_exists());
}

void quantized_model_is_installed()
{
  const harness::TemporaryHome home;
  model_test::place_model("base");
  model_test::place_quantizer(COPY);
  ASSERT(tag_from(model::quantize_model("base", "q5_0")).empty());
  ASSERT(model::is_model_installed("base-q5_0"));
  ASSERT(!staged_file_exists());
}

void installed_quantized_model_is_not_rebuilt()
{
  const harness::TemporaryHome home;
  model_test::place_model("base");
  model_test::place_quantizer(COPY);
  ASSERT(tag_from(model::quantize_model("base", "q5_0")).empty());
  model_test::place_quantizer("exit 17");
  ASSERT(tag_from(model::quantize_model("base", "q5_0")).empty());
}

} // namespace

int main()
{
  unknown_quant_is_refused();
  missing_source_model_is_refused();
  missing_quantizer_is_reported();
  failed_quantizer_leaves_nothing_behind();
  quantized_model_is_installed();
  installed_quantized_model_is_not_rebuilt();
}

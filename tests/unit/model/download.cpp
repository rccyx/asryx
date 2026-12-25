#include "harness/home.hpp"
#include "harness/outcome.hpp"
#include "model/commands.hpp"
#include "model/tools.hpp"

#include <filesystem>
#include <libassert/assert.hpp>
#include <string>

namespace {

using harness::tag_from;

const std::string NAME = "tiny.en";

void missing_whisper_checkout_is_reported()
{
  const harness::TemporaryHome home;
  ASSERT(tag_from(model::install_model(NAME)) == "WhisperCheckoutMissing");
}

void truncated_download_is_not_installed()
{
  const harness::TemporaryHome home;
  model_test::place_downloader(model::full_model_bytes(NAME) / 2);
  ASSERT(tag_from(model::install_model(NAME)) == "ModelDownloadIncomplete");
  ASSERT(!std::filesystem::exists(model::get_model_path(NAME)));
}

void truncated_download_is_replaced_by_the_next_install()
{
  const harness::TemporaryHome home;
  const auto bytes = model::full_model_bytes(NAME);
  model_test::place_downloader(bytes / 2);
  ASSERT(tag_from(model::install_model(NAME)) == "ModelDownloadIncomplete");
  model_test::place_downloader(bytes);
  ASSERT(tag_from(model::install_model(NAME)).empty());
  ASSERT(std::filesystem::file_size(model::get_model_path(NAME)) == bytes);
}

void truncated_installed_model_counts_as_missing()
{
  const harness::TemporaryHome home;
  model_test::place_model(NAME);
  std::filesystem::resize_file(model::get_model_path(NAME), model::full_model_bytes(NAME) / 2);
  ASSERT(!model::is_model_installed(NAME));
}

void truncated_quantized_model_counts_as_missing()
{
  const harness::TemporaryHome home;
  const auto quantized = NAME + "-q4_0";
  model_test::place_model(quantized);
  std::filesystem::resize_file(model::get_model_path(quantized),
                               model::full_model_bytes(NAME) / 10);
  ASSERT(!model::is_model_installed(quantized));
}

} // namespace

int main()
{
  missing_whisper_checkout_is_reported();
  truncated_download_is_not_installed();
  truncated_download_is_replaced_by_the_next_install();
  truncated_installed_model_counts_as_missing();
  truncated_quantized_model_counts_as_missing();
}

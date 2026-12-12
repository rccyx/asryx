#include "app/app.hpp"
#include "app/settings.hpp"
#include "config/config.hpp"
#include "constants/constants.hpp"
#include "platform/fs.hpp"
#include "runtime/context.hpp"
#include "runtime/runtime.hpp"
#include "runtime/stream/stream.hpp"
#include "tests/model_store.hpp"
#include "tests/tests.hpp"

#include <filesystem>
#include <iostream>
#include <libassert/assert.hpp>
#include <string>
#include <vector>

namespace {

using platform::Exit;

std::filesystem::path runtime_file(const std::string& name)
{
  return platform::get_runtime_directory() / name;
}

void clean_runtime_files()
{
  for (const auto name :
       {constants::runtime::recorder_pid_file, constants::runtime::recorder_wav_file,
        constants::runtime::recorder_error_file, constants::runtime::cancel_marker_file,
        constants::runtime::state_file})
  {
    ASSERT(platform::safe_delete_file(runtime_file(std::string(name))).has_value());
  }
}

bool recording_files_exist()
{
  return std::filesystem::exists(
             runtime_file(std::string(constants::runtime::recorder_pid_file))) ||
         std::filesystem::exists(
             runtime_file(std::string(constants::runtime::recorder_wav_file))) ||
         std::filesystem::exists(runtime_file(std::string(constants::runtime::state_file)));
}

void reset_config()
{
  config::Config cfg;
  cfg.language = std::string(constants::config::english_language);
  ASSERT(config::save_config(cfg).has_value());
}

void assert_control_command_does_not_record(const std::vector<std::string>& args)
{
  clean_runtime_files();
  ASSERT(app::run(args) == Exit::ok);
  ASSERT(runtime::status() == constants::runtime::idle_state);
  ASSERT(!recording_files_exist());
}

void assert_refused(const std::vector<std::string>& args, Exit expected)
{
  clean_runtime_files();
  ASSERT(app::run(args) == expected);
  ASSERT(runtime::status() == constants::runtime::idle_state);
  ASSERT(!recording_files_exist());
}

config::Config loaded_config()
{
  auto loaded = config::load_config();
  ASSERT(loaded.has_value());
  return *loaded;
}

} // namespace

void run_test_app()
{
  model_store::write_default_model_and_vad();
  reset_config();
  clean_runtime_files();

  ASSERT(app::run({}) == Exit::ok);
  ASSERT(runtime::status() == constants::runtime::recording_state);
  ASSERT(recording_files_exist());
  ASSERT(runtime::stream::active(platform::get_runtime_directory()));
  ASSERT(app::run({"cancel"}) == Exit::ok);
  ASSERT(!runtime::stream::active(platform::get_runtime_directory()));

  const std::vector<std::vector<std::string>> control_commands = {
      {"status"},
      {"--language", "en"},
      {"--model", "list"},
      {"--model", "install", "base.en"},
      {"--model", "use", "base.en"},
      {"--model", "uninstall", "tiny.en"},
      {"--pipe-to", "tee -a ~/x.txt"},
      {"--prompt", "Project Atlas, Kubernetes, PostgreSQL, OAuth"},
      {"cancel"},
  };
  for (const auto& command : control_commands) {
    assert_control_command_does_not_record(command);
  }

  auto cfg = loaded_config();
  ASSERT(cfg.pipe_to == std::string("tee -a ~/x.txt"));
  ASSERT(cfg.prompt == std::string("Project Atlas, Kubernetes, PostgreSQL, OAuth"));

  assert_control_command_does_not_record({"--no-pipe"});
  cfg = loaded_config();
  ASSERT(cfg.pipe_to == std::string(""));
  ASSERT(cfg.prompt == std::string("Project Atlas, Kubernetes, PostgreSQL, OAuth"));

  assert_control_command_does_not_record({"--no-prompt"});
  ASSERT(loaded_config().prompt == std::string(""));

  assert_refused({"--output", "clipboard"}, Exit::usage);
  assert_refused({"--output", "exec", "--pipe-to", "tee -a ~/x.txt"}, Exit::usage);
  assert_refused({"--model"}, Exit::usage);
  assert_refused({"--pipe-to", ""}, Exit::usage);
  assert_refused({"--prompt", ""}, Exit::usage);
  assert_refused({"--model", "install", "not-a-model"}, Exit::usage);
  assert_refused({"--language", "jrnfejfef"}, Exit::usage);

  // a prompt past whisper's limit is refused and nothing is saved
  runtime_test::state().prompt_tokens = 300;
  ASSERT(tag_from(app::set_prompt("too long")) == "PromptTooLong");
  ASSERT(loaded_config().prompt.empty());
  runtime_test::state().prompt_tokens = 10;

  model_store::delete_default_model_and_vad();
  std::cout << "test_app passed\n";
}

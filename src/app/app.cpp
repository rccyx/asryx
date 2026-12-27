#include "app/app.hpp"

#include "app/settings.hpp"
#include "model/commands.hpp"
#include "platform/fs.hpp"
#include "platform/report.hpp"
#include "runtime/runtime.hpp"

#include <iostream>
#include <ryx/ryx.hpp>
#include <vector>

namespace app {

namespace {

using platform::Exit;
using Args = std::vector<std::string>;

Exit _usage()
{
  std::cerr << "error: invalid arguments\n\n"
            << "asryx - native Linux voice to text toggle\n\n"
            << "Usage:\n"
            << "  asryx                           Toggle recording/transcription\n"
            << "  asryx cancel                    Cancel recording/transcription\n"
            << "  asryx status                    Print runtime state\n"
            << "  asryx --pipe-to <command>       Set post-copy pipe command\n"
            << "  asryx --no-pipe                 Clear post-copy pipe command\n"
            << "  asryx --language <code|auto>    Select transcription language\n"
            << "  asryx --prompt <text>           Set Whisper prompt\n"
            << "  asryx --no-prompt               Clear Whisper prompt\n"
            << "  asryx --model list              List available model sizes\n"
            << "  asryx --model install <name>    Install a model\n"
            << "  asryx --model quantize <name> <quant>\n"
            << "  asryx --model use <name>        Select active model\n"
            << "  asryx --model uninstall <name>  Uninstall a model\n";
  return Exit::usage;
}

auto _fail(Exit code)
{
  return [code](const auto& failure) {
    std::cerr << platform::render(failure) << '\n';
    return code;
  };
}

Exit _saved(const config::Config&)
{
  return Exit::ok;
}

Exit _install(const std::string& name)
{
  return model::install_model(name).match(
      [](const model::InstallPlan& plan) {
        std::cout << "Model " << plan.name
                  << (plan.installed ? " is already installed.\n" : " installed successfully.\n");
        return Exit::ok;
      },
      ryx::on<"ModelUnsupported">(_fail(Exit::usage)),
      ryx::on<"WhisperCheckoutMissing">(_fail(Exit::unavailable)),
      ryx::on<"ModelDownloadFailed">(_fail(Exit::unavailable)),
      ryx::on<"ModelDownloadRejected">(_fail(Exit::unavailable)),
      ryx::on<"ModelDownloadIncomplete">(_fail(Exit::unavailable)),
      ryx::on<"ModelStoreFailed">(_fail(Exit::io)));
}

Exit _quantize(const std::string& name, const std::string& quant)
{
  return model::quantize_model(name, quant)
      .match(
          [](const model::QuantizePlan& plan) {
            std::cout << "Model " << plan.name << "-" << plan.quant
                      << (plan.installed ? " is already installed.\n"
                                         : " quantized successfully.\n");
            return Exit::ok;
          },
          ryx::on<"ModelUnsupported">(_fail(Exit::usage)),
          ryx::on<"QuantUnsupported">(_fail(Exit::usage)),
          ryx::on<"ModelNotInstalled">(_fail(Exit::config)),
          ryx::on<"QuantizerMissing">(_fail(Exit::unavailable)),
          ryx::on<"QuantizeFailed">(_fail(Exit::unavailable)),
          ryx::on<"QuantizeRejected">(_fail(Exit::software)),
          ryx::on<"ModelStoreFailed">(_fail(Exit::io)));
}

Exit _use(const std::string& name)
{
  return model::use_model(name).match(
      [](const config::Config& cfg) {
        std::cout << "Using model: " << cfg.model << "\n";
        return Exit::ok;
      },
      ryx::on<"ConfigUnreadable">(_fail(Exit::config)),
      ryx::on<"ModelUnsupported">(_fail(Exit::usage)),
      ryx::on<"LanguageUnsupported">(_fail(Exit::config)),
      ryx::on<"LanguageNeedsMultilingual">(_fail(Exit::usage)),
      ryx::on<"ModelNotInstalled">(_fail(Exit::config)),
      ryx::on<"ConfigSaveFailed">(_fail(Exit::io)));
}

Exit _language(const std::string& language)
{
  return model::use_language(language).match(
      [](const config::Config& cfg) {
        std::cout << "Using language: " << cfg.language << "\n";
        return Exit::ok;
      },
      ryx::on<"ConfigUnreadable">(_fail(Exit::config)),
      ryx::on<"ModelUnsupported">(_fail(Exit::config)),
      ryx::on<"LanguageUnsupported">(_fail(Exit::usage)),
      ryx::on<"LanguageNeedsMultilingual">(_fail(Exit::usage)),
      ryx::on<"ConfigSaveFailed">(_fail(Exit::io)));
}

Exit _uninstall(const std::string& name)
{
  return model::uninstall_model(name).match(
      [&name](bool removed) {
        std::cout << "Model " << name
                  << (removed ? " uninstalled successfully.\n" : " is not installed.\n");
        return Exit::ok;
      },
      ryx::on<"ModelUnsupported">(_fail(Exit::usage)),
      ryx::on<"ConfigUnreadable">(_fail(Exit::config)), ryx::on<"ModelActive">(_fail(Exit::usage)),
      ryx::on<"ModelDeleteFailed">(_fail(Exit::io)));
}

Exit _list()
{
  return ryx::run<"ModelsUnlistable">(model::list_models)
      .msg<"couldn't list the models">()
      .match([] { return Exit::ok; }, ryx::on<"ModelsUnlistable">(_fail(Exit::config)));
}

Exit _pipe_to(const std::string& command)
{
  return set_pipe_to(command).match(_saved, ryx::on<"PipeEmpty">(_fail(Exit::usage)),
                                    ryx::on<"ConfigUnreadable">(_fail(Exit::config)),
                                    ryx::on<"ConfigSaveFailed">(_fail(Exit::io)));
}

Exit _prompt(const std::string& prompt)
{
  return set_prompt(prompt).match(_saved, ryx::on<"PromptEmpty">(_fail(Exit::usage)),
                                  ryx::on<"ConfigUnreadable">(_fail(Exit::config)),
                                  ryx::on<"ModelNotInstalled">(_fail(Exit::config)),
                                  ryx::on<"ModelUnloadable">(_fail(Exit::data)),
                                  ryx::on<"PromptTooLong">(_fail(Exit::usage)),
                                  ryx::on<"ConfigSaveFailed">(_fail(Exit::io)));
}

Exit _no_pipe()
{
  return clear_pipe_to().match(_saved, ryx::on<"ConfigUnreadable">(_fail(Exit::config)),
                               ryx::on<"ConfigSaveFailed">(_fail(Exit::io)));
}

Exit _no_prompt()
{
  return clear_prompt().match(_saved, ryx::on<"ConfigUnreadable">(_fail(Exit::config)),
                              ryx::on<"ConfigSaveFailed">(_fail(Exit::io)));
}

Exit _status()
{
  std::cout << runtime::status() << "\n";
  return Exit::ok;
}

Exit _model(const Args& args)
{
  const auto& action = args[1];
  if (args.size() == 2 && action == "list") {
    return _list();
  }
  if (args.size() == 3 && action == "install") {
    return _install(args[2]);
  }
  if (args.size() == 3 && action == "use") {
    return _use(args[2]);
  }
  if (args.size() == 3 && action == "uninstall") {
    return _uninstall(args[2]);
  }
  if (args.size() == 4 && action == "quantize") {
    return _quantize(args[2], args[3]);
  }
  return _usage();
}

Exit _single_command(const std::string& command)
{
  if (command == "cancel") {
    return runtime::cancel();
  }
  if (command == "status") {
    return _status();
  }
  if (command == "--no-pipe") {
    return _no_pipe();
  }
  if (command == "--no-prompt") {
    return _no_prompt();
  }
  if (command == "transcription-worker") {
    return runtime::run_worker();
  }
  return _usage();
}

Exit _dispatch(const Args& args)
{
  if (args.empty()) {
    return runtime::toggle();
  }
  const auto& command = args[0];
  if (args.size() == 1)
    return _single_command(command);
  if (args.size() == 2 && command == "--pipe-to") {
    return _pipe_to(args[1]);
  }
  if (args.size() == 2 && command == "--prompt") {
    return _prompt(args[1]);
  }
  if (args.size() == 2 && command == "--language") {
    return _language(args[1]);
  }
  if (args.size() >= 2 && command == "--model") {
    return _model(args);
  }
  return _usage();
}

} // namespace

Exit run(const std::vector<std::string>& args)
{
  return ryx::run<"HomeUnset">(platform::home)
      .msg<"HOME must be set to an absolute path">()
      .match([&args](const std::filesystem::path&) { return _dispatch(args); },
             ryx::on<"HomeUnset">(_fail(Exit::config)));
}

} // namespace app

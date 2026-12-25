#ifndef ASRYX_RUNTIME_TRANSCRIPTION_TRANSCRIPTION_HPP
#define ASRYX_RUNTIME_TRANSCRIPTION_TRANSCRIPTION_HPP

#include "config/config.hpp"
#include "engine/engine.hpp"
#include "platform/fs.hpp"
#include "platform/process.hpp"
#include "runtime/session/session.hpp"
#include "runtime/transcription/plan.hpp"

#include <filesystem>
#include <optional>
#include <ryx/ryx.hpp>
#include <string>
#include <sys/types.h>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime::transcription {

struct Delivery
{
  std::filesystem::path dir;
  std::string output;
  bool retain = false;
  bool partial = false;
  config::Config config;
  std::vector<std::string> clipboard;
  platform::ExitStatus copied;
  bool pipe_failed = false;
  std::string review{};
};

ryx::Result<Delivery, std::error_code> copy(Delivery& delivery);
ryx::Result<Delivery, std::error_code> pipe(Delivery& delivery);
ryx::Result<void, platform::FileFault> conclude(Delivery& delivery);

inline auto deliver(Delivery delivery)
{
  return ryx::run<"ClipboardUnavailable">(
             [delivery = std::move(delivery)]() mutable -> ryx::Result<Delivery, std::string> {
               if (session::cancel_requested(delivery.dir)) {
                 return ryx::ok(std::move(delivery));
               }
               return engine::clipboard_command().transform(
                   [&delivery](std::vector<std::string> command) {
                     delivery.clipboard = std::move(command);
                     return std::move(delivery);
                   });
             })
      .msg<"no clipboard for this session type, asryx supports wayland and x11">()
      .next<"ClipboardFailed">(copy)
      .msg<"couldn't run the clipboard tool">()
      .next<"ClipboardRejected">(
          [](Delivery& delivery) -> ryx::Result<Delivery, platform::ExitStatus> {
            if (session::cancel_requested(delivery.dir)) {
              return ryx::ok(std::move(delivery));
            }
            return platform::succeeded(delivery.copied).transform([&delivery] {
              return std::move(delivery);
            });
          })
      .msg<"the clipboard tool failed, the transcript wasn't copied">()
      .next<"ConfigUnreadable">([](Delivery& delivery) -> ryx::Result<Delivery, std::error_code> {
        if (delivery.partial || session::cancel_requested(delivery.dir)) {
          return ryx::ok(std::move(delivery));
        }
        return config::load_session(delivery.dir).transform([&delivery](config::Config cfg) {
          delivery.config = std::move(cfg);
          return std::move(delivery);
        });
      })
      .msg<"couldn't read the config (transcript copied)">()
      .next<"PipeFailed">(pipe)
      .msg<"couldn't run the pipe target">()
      .next<"DeliveryUnsettled">(conclude)
      .msg<"couldn't clean up after delivering">();
}

ryx::Result<std::optional<Delivery>, platform::FileFault> settle(const std::filesystem::path& dir,
                                                                 engine::Transcript& transcript);

template <class Settle> auto settled(Settle settle)
{
  return ryx::run<"SessionUnsettled">(std::move(settle))
      .template msg<"couldn't settle the transcription session">();
}

inline auto transcribe_session(const std::filesystem::path& dir)
{
  return config::read([dir] { return config::load_session(dir); })
      .next([dir](const config::Config& cfg) { return plan(dir, cfg); })
      .next<"RecordingUntranscribable">(
          [](const Plan& ready) { return engine::transcribe(ready.request); })
      .msg<"couldn't transcribe the recording">();
}

inline auto stop_and_transcribe(const std::filesystem::path& dir, pid_t recorder)
{
  return session::stop_recorder(recorder)
      .next([dir](std::optional<int>) { return session::mark_transcribing(dir); })
      .next([dir] { return transcribe_session(dir); })
      .next([dir](engine::Transcript& transcript) {
        return settled([dir, &transcript] { return settle(dir, transcript); });
      })
      .ctx(dir);
}

} // namespace runtime::transcription

#endif // ASRYX_RUNTIME_TRANSCRIPTION_TRANSCRIPTION_HPP

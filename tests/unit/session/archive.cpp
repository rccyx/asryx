#include "harness/home.hpp"
#include "platform/fs.hpp"
#include "runtime/session/storage.hpp"

#include <filesystem>
#include <fstream>
#include <libassert/assert.hpp>
#include <set>
#include <string>

namespace {

namespace fs = std::filesystem;

fs::path finish_session(const std::string& audio)
{
  const auto dir = platform::get_runtime_directory();
  fs::create_directories(dir);
  std::ofstream(dir / "recording.wav") << audio;
  const auto kept = runtime::session::retain(dir).value();
  ASSERT(!fs::exists(dir));
  return kept;
}

void newest_session_is_always_latest()
{
  const harness::TemporaryHome home;
  finish_session("first");
  const auto latest = finish_session("second");
  ASSERT(latest.filename() == "latest");
  ASSERT(platform::read_file(latest / "recording.wav").value() == "second");
}

void sessions_finished_in_the_same_second_are_all_kept()
{
  const harness::TemporaryHome home;
  finish_session("first");
  finish_session("second");
  const auto latest = finish_session("third");
  std::multiset<std::string> audio;
  for (const auto& entry : fs::directory_iterator(latest.parent_path())) {
    audio.insert(platform::read_file(entry.path() / "recording.wav").value());
  }
  const std::multiset<std::string> finished = {"first", "second", "third"};
  ASSERT(audio == finished);
}

} // namespace

int main()
{
  newest_session_is_always_latest();
  sessions_finished_in_the_same_second_are_all_kept();
}

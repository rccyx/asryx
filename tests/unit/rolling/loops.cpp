#include "rolling/recording.hpp"

namespace {

using namespace rolling_test;

void loop_every_retry_repeats_is_dropped_and_reported()
{
  Recording recording(20 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    for (auto& word : words) {
      word.text = " repeat";
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.transcript().empty());
  ASSERT(jobs.unresolved().starts_with("0\t320000\t"));
}

void confident_loop_is_replaced_by_a_clean_retry()
{
  Recording recording(20 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    if (input.purpose != r::DecodePurpose::beam) {
      for (std::size_t i = 0; i < words.size(); ++i) {
        words[i].text = i % 2 == 0 ? " Again," : " again";
      }
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(!jobs.transcript().contains("gain"));
  ASSERT(jobs.transcript().ends_with(" w18 w19"));
}

void looping_retry_never_replaces_junk()
{
  Recording recording(20 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    if (input.purpose == r::DecodePurpose::primary) {
      return ryx::ok(heard({
          {0, input.samples.size(), " Thank you."}
      }));
    }
    auto words = seconds(input);
    for (auto& word : words) {
      word.text = " again";
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.transcript().empty());
  ASSERT(!jobs.unresolved().empty());
}

} // namespace

int main()
{
  loop_every_retry_repeats_is_dropped_and_reported();
  confident_loop_is_replaced_by_a_clean_retry();
  looping_retry_never_replaces_junk();
}

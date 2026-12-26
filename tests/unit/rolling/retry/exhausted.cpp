#include "rolling/recording.hpp"

namespace {

using namespace rolling_test;

void sparse_output_is_dropped_after_three_failed_retries()
{
  Recording recording(20 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput) {
    return ryx::ok(heard({
        {0, 20 * r::RATE, " Thank you for watching."}
    }));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.transcript().empty());
  ASSERT(jobs.unresolved().contains("empty_or_sparse"));
  ASSERT(recording.reads.size() == 3);
}

void failed_attempts_keep_primary_and_later_text()
{
  Recording recording(45 * r::RATE);
  unsigned repairs = 0;
  unsigned batches = 0;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    auto words = seconds(input);
    if (input.purpose == r::DecodePurpose::batch) {
      ++batches;
      ASSERT(input.audio.end == recording.samples.size());
      words.erase(words.begin() + 8, words.begin() + 15);
    }
    else if (input.purpose != r::DecodePurpose::primary) {
      ++repairs;
      return ryx::ok(heard({
          {0, input.samples.size(), ","}
      }));
    }
    else if (input.audio.begin == 0) {
      words.erase(words.begin() + 8, words.begin() + 15);
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  const auto previous = jobs.transcript();
  ASSERT(!finish(jobs));
  ASSERT(jobs.transcript() == previous);
  ASSERT(previous.contains(" w7 w15"));
  ASSERT(previous.ends_with(" w44"));
  ASSERT(repairs == 4);
  ASSERT(batches == 0);
  ASSERT(jobs.unresolved().contains("128000\t240000\tspeech_gap"));
}

void full_window_of_doubtful_words_is_kept_for_review()
{
  Recording recording(5 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    for (auto& word : words) {
      word.confidence = 0.1F;
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.transcript() == " w0 w1 w2 w3 w4");
  ASSERT(jobs.unresolved().contains("empty_or_sparse"));
  ASSERT(recording.reads.size() == 3);
}

void missing_tail_remains_visible_after_failed_recovery()
{
  Recording recording(29 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    std::erase_if(words,
                  [&](const r::Word& word) { return word.begin + input.audio.begin >= r::TARGET; });
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.unresolved().contains("400000\t464000"));
  ASSERT(jobs.transcript().ends_with(" w24"));
}

void failed_inference_stays_unresolved()
{
  Recording recording(r::RATE);
  auto jobs = recording.jobs(
      [](r::DecodeInput) { return ryx::ok(r::Hypothesis{.words = {}, .failure = -7}); });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.unresolved().contains("whisper_failed"));
}

} // namespace

int main()
{
  sparse_output_is_dropped_after_three_failed_retries();
  failed_attempts_keep_primary_and_later_text();
  full_window_of_doubtful_words_is_kept_for_review();
  missing_tail_remains_visible_after_failed_recovery();
  failed_inference_stays_unresolved();
}

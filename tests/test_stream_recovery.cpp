#include "tests/rolling_fakes.hpp"
#include "tests/tests.hpp"

#include <algorithm>
#include <iostream>
#include <tuple>
#include <vector>

namespace {
using namespace rolling_fakes;

void punctuation_recovers_during_capture()
{
  Recording recording(r::TARGET);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    if (input.purpose == r::DecodePurpose::primary) {
      return ryx::ok(heard({
          {0, r::TARGET, ","}
      }));
    }
    return ryx::ok(heard(seconds(input)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(jobs.pending());
  ASSERT(jobs.transcript().empty());
  ASSERT(jobs.recover_one());
  ASSERT(!jobs.pending());
  ASSERT(jobs.transcript().ends_with(" w24"));
  ASSERT(finish(jobs));
}

void sparse_output_recovers_once()
{
  Recording recording(20 * r::RATE);
  unsigned retries = 0;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    if (input.purpose == r::DecodePurpose::primary) {
      return ryx::ok(heard({
          {0, 20 * r::RATE, " Welcome welcome"}
      }));
    }
    ++retries;
    return ryx::ok(heard(seconds(input)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(retries == 1);
  ASSERT(jobs.transcript().contains(" w1 w2 w3"));
  ASSERT(jobs.transcript().ends_with(" w19"));
}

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

void thank_you_over_long_speech_is_replaced_by_the_retry()
{
  Recording recording(10 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    if (input.purpose == r::DecodePurpose::primary) {
      return ryx::ok(heard({
          {0, 10 * r::RATE, " Thank you."}
      }));
    }
    return ryx::ok(heard(seconds(input)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript() == " w0 w1 w2 w3 w4 w5 w6 w7 w8 w9");
}

void no_two_attempts_repeat_the_same_decode()
{
  Recording recording(80 * r::RATE);
  std::vector<std::tuple<r::DecodePurpose, std::uint64_t, std::uint64_t>> tried;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    if (input.purpose != r::DecodePurpose::primary) {
      tried.emplace_back(input.purpose, input.audio.begin, input.audio.end);
      return ryx::ok(heard({}));
    }
    return ryx::ok(heard(input.audio.begin == 20 * r::RATE ? r::Words{} : seconds(input)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  // the split attempt decodes both halves
  ASSERT(tried.size() == 4);
  std::ranges::sort(tried);
  ASSERT(std::ranges::adjacent_find(tried) == tried.end());
}

void ordinary_thank_you_needs_no_retry()
{
  Recording recording(r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    ASSERT(input.purpose == r::DecodePurpose::primary);
    return ryx::ok(heard({
        {0, r::RATE, " Thank you."}
    }));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript() == " Thank you.");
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

void localized_retry_fills_missing_middle()
{
  Recording recording(45 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    if (input.purpose == r::DecodePurpose::primary) {
      std::erase_if(words, [&](const r::Word& word) {
        const auto pos = word.begin + input.audio.begin;
        return pos >= 8 * r::RATE && pos < 15 * r::RATE;
      });
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(jobs.transcript().contains(" w7 w8 w9 w10 w11 w12 w13 w14 w15"));
  ASSERT(jobs.transcript().ends_with(" w44"));
}

void first_usable_retry_is_accepted()
{
  Recording recording(20 * r::RATE);
  unsigned retry = 0;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    if (input.purpose == r::DecodePurpose::primary || input.purpose == r::DecodePurpose::batch) {
      return ryx::ok(heard({}));
    }
    auto words = seconds(input);
    ++retry;
    for (auto& word : words) {
      word.text += std::to_string(retry);
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(retry == 1);
  ASSERT(jobs.unresolved().empty());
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

void most_confident_failed_attempt_is_kept()
{
  Recording recording(5 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    const bool beam = input.purpose == r::DecodePurpose::beam;
    auto words = seconds(input);
    for (auto& word : words) {
      word.text += beam ? "b" : "";
      word.confidence = beam ? 0.5F : 0.3F;
    }
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.transcript() == " w0b w1b w2b w3b w4b");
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

void cancel_stops_immediately()
{
  Recording recording(r::TARGET);
  auto jobs = recording.jobs([](r::DecodeInput) -> Decoded {
    return ryx::err(std::make_error_code(std::errc::operation_canceled));
  });
  const auto failed = jobs.append(recording.samples);
  ASSERT(!failed);
  ASSERT(failed.error().cause == std::errc::operation_canceled);
  ASSERT(!jobs.pending());
}

void multilingual_punctuation_is_not_speech()
{
  namespace vad = engine::transcription::vad;
  ASSERT(vad::content_units("……。،؛") == 0);
  ASSERT(vad::content_units("yes") == 1);
  ASSERT(vad::content_units("مرحبا") > 0);
  ASSERT(vad::looks_suspicious(",", 0.2));
  ASSERT(!vad::retry_is_better(",", "hello", 30));
}

} // namespace
void run_test_stream_recovery()
{
  punctuation_recovers_during_capture();
  sparse_output_recovers_once();
  sparse_output_is_dropped_after_three_failed_retries();
  thank_you_over_long_speech_is_replaced_by_the_retry();
  no_two_attempts_repeat_the_same_decode();
  ordinary_thank_you_needs_no_retry();
  failed_attempts_keep_primary_and_later_text();
  localized_retry_fills_missing_middle();
  first_usable_retry_is_accepted();
  failed_inference_stays_unresolved();
  full_window_of_doubtful_words_is_kept_for_review();
  most_confident_failed_attempt_is_kept();
  confident_loop_is_replaced_by_a_clean_retry();
  looping_retry_never_replaces_junk();
  cancel_stops_immediately();
  multilingual_punctuation_is_not_speech();
  std::cout << "test_stream_recovery passed\n";
}

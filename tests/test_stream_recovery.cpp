#include "tests/rolling_fakes.hpp"
#include "tests/tests.hpp"

#include <iostream>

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
  for (unsigned i = 0; i < 3; ++i) {
    ASSERT(jobs.pending());
    ASSERT(jobs.recover_one());
  }
  ASSERT(!jobs.pending());
  ASSERT(jobs.transcript().ends_with(" w24"));
  ASSERT(finish(jobs));
}

void _vary_reading(r::Words& words, unsigned retries)
{
  if (retries == 1 || retries == 4) {
    for (auto& word : words) {
      word.text += retries == 1 ? "x" : "y";
    }
  }
  if (retries == 2) {
    words[4].text = " alternate";
  }
  if (retries == 3) {
    words[5].text = " different";
  }
  if (retries == 5) {
    words.front().text = " W0,";
  }
}

void five_retries_choose_one_complete_reading()
{
  Recording recording(20 * r::RATE);
  unsigned retries = 0;
  auto jobs = recording.jobs([&](r::DecodeInput input) {
    ASSERT(input.purpose != r::DecodePurpose::batch);
    if (input.purpose == r::DecodePurpose::primary) {
      return ryx::ok(heard({
          {0,            10 * r::RATE, " Thank"},
          {10 * r::RATE, r::TARGET,    " you." }
      }));
    }
    auto words = seconds(input);
    _vary_reading(words, ++retries);
    return ryx::ok(heard(std::move(words)));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(finish(jobs));
  ASSERT(retries == 5);
  ASSERT(jobs.transcript() ==
         " W0, w1 w2 w3 w4 w5 w6 w7 w8 w9 w10 w11 w12 w13 w14 w15 w16 w17 w18 w19");
}

void repeated_hallucination_stays_in_the_session()
{
  Recording recording(20 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput) {
    return ryx::ok(heard({
        {0, 20 * r::RATE, " Thank you for watching."}
    }));
  });
  ASSERT(jobs.append(recording.samples));
  ASSERT(!finish(jobs));
  ASSERT(jobs.review_only());
  ASSERT(jobs.transcript() == " Thank you for watching.");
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
  ASSERT(repairs == 5);
  ASSERT(batches == 1);
  ASSERT(jobs.unresolved().contains("128000\t240000\tspeech_gap"));
}

void batch_can_fill_a_missing_middle()
{
  Recording recording(45 * r::RATE);
  auto jobs = recording.jobs([](r::DecodeInput input) {
    auto words = seconds(input);
    if (input.purpose != r::DecodePurpose::batch) {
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

void unrelated_retries_do_not_form_consensus()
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
  ASSERT(!finish(jobs));
  ASSERT(retry == 5);
  ASSERT(jobs.unresolved().contains("empty"));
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

void identical_low_confidence_retries_do_not_establish_success()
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
  ASSERT(jobs.unresolved().contains("low_confidence"));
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
  five_retries_choose_one_complete_reading();
  repeated_hallucination_stays_in_the_session();
  ordinary_thank_you_needs_no_retry();
  failed_attempts_keep_primary_and_later_text();
  batch_can_fill_a_missing_middle();
  unrelated_retries_do_not_form_consensus();
  failed_inference_stays_unresolved();
  identical_low_confidence_retries_do_not_establish_success();
  cancel_stops_immediately();
  multilingual_punctuation_is_not_speech();
  std::cout << "test_stream_recovery passed\n";
}

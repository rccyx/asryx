#ifndef ASRYX_TESTS_TESTS_HPP
#define ASRYX_TESTS_TESTS_HPP

#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

void run_test_config();
void run_test_audio();
void run_test_app();
void run_test_model();
void run_test_lock();
void run_test_process();
void run_test_runtime();
void run_test_stream();
void run_test_stream_coverage();
void run_test_stream_recovery();
void run_test_stream_lifecycle();
void run_test_stream_silence();
void run_test_stream_jobs();
void run_test_follow();

// the tag a materialized chain failed with, empty when it succeeded. tests assert
// on this, never on rendered text
template <class Outcome> std::string_view tag_of(const Outcome& outcome)
{
  if (outcome) {
    return {};
  }
  return std::visit([](const auto& failure) { return failure.tag(); }, outcome.error());
}

// runs a chain to its outcome, so a test can look at the value or the failure
template <class Chain> typename std::decay_t<Chain>::Outcome outcome_of(Chain&& chain)
{
  return std::forward<Chain>(chain);
}

// the tag a chain fails with when run, empty when it succeeds
template <class Chain> std::string_view tag_from(Chain&& chain)
{
  return tag_of(outcome_of(std::forward<Chain>(chain)));
}

#endif // ASRYX_TESTS_TESTS_HPP

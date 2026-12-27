#ifndef ASRYX_TESTS_HARNESS_OUTCOME_HPP
#define ASRYX_TESTS_HARNESS_OUTCOME_HPP

#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace harness {

template <class Chain> typename std::decay_t<Chain>::Outcome outcome_of(Chain&& chain)
{
  return std::forward<Chain>(chain);
}

// the tag a chain fails with, empty when it succeeds
template <class Chain> std::string_view tag_from(Chain&& chain)
{
  const auto outcome = outcome_of(std::forward<Chain>(chain));
  if (outcome) {
    return {};
  }
  return std::visit([](const auto& failure) { return failure.tag(); }, outcome.error());
}

} // namespace harness

#endif // ASRYX_TESTS_HARNESS_OUTCOME_HPP

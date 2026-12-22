// The fuzz target's model (fuzz/live_ranges.hpp) in ordinary builds: random calls under every
// policy, and one refusal at each request the provider gets, which a fuzzer reaches only by
// luck. It panics on the first difference, so a case that returns has found none; what the
// cases check besides is that their inputs reach what they are for.
#include "../fuzz/live_ranges.hpp"

#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

// Random bytes make calls of every kind; `policy` and `options` as an input's first two.
std::vector<std::uint8_t> calls(std::uint8_t policy, std::uint8_t options, std::uint32_t seed,
                                std::size_t bytes) {
  std::mt19937 random(seed);
  std::vector<std::uint8_t> input{policy, options};
  while (input.size() < bytes)
    input.push_back(static_cast<std::uint8_t>(random()));
  return input;
}

} // namespace

TEST_CASE("gheap fuzz check: random calls agree with the model under every policy and option") {
  gheap_fuzz::summary all;
  for (std::uint8_t policy = 0; policy < 8; ++policy)
    for (std::uint8_t bit = 0; bit < 7; ++bit) {
      const auto options = static_cast<std::uint8_t>((1u << bit) >> 1); // none, then each alone
      const auto one = gheap_fuzz::run(calls(policy, options, policy * 8u + bit, 3000));
      CHECK(one.calls > 300u);
      all.refused += one.refused;
      all.adopted += one.adopted;
      all.remote += one.remote;
    }
  CHECK(all.refused > 100u);
  CHECK(all.adopted > 100u);
  CHECK(all.remote > 1000u);
}

TEST_CASE("gheap fuzz check: a refusal at any request the provider gets leaves all in order") {
  for (std::uint8_t policy = 0; policy < 8; ++policy) {
    const std::vector<std::uint8_t> input = calls(policy, 16, 100u + policy, 600);
    const std::size_t requests = gheap_fuzz::run(input).requests;
    CHECK(requests > 10u);
    for (std::size_t request = 0; request < requests; ++request)
      (void)gheap_fuzz::run(input, request);
  }
}

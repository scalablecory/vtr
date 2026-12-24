// random::hardware_source<Hw>: the retry and health-check policy for a CPU random-number
// instruction pair, independent of the instructions themselves, so it is tested on the host
// with a scripted fake and used on bare metal with the real instructions
// (platform::cpu_entropy wraps it with RDSEED and RDRAND).
//
// `Hw` supplies:
//   bool has_seed(), has_rand()          which instructions exist
//   bool seed(std::uint64_t&)            one attempt at the entropy-source instruction
//   bool rand(std::uint64_t&)            one attempt at the DRBG instruction
//   void pause()                          spin hint between seed retries
//
// Per 64-bit word: up to `seed_retries` seed attempts, then up to `rand_retries` rand
// attempts (Intel's guidance: RDRAND failing 10 times in a row indicates a fault). A word
// that equals the previous word (repetition-count test, SP 800-90B 4.4.1 with cutoff 2 for
// 64-bit samples), or is all zeros or all ones (seen from broken parts that still report
// success), is discarded; more than `max_discards` discards in a row fails the fill.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/random/entropy.hpp>

namespace vtr::random {

struct hardware_stats {
  std::uint64_t seed_words = 0, rand_words = 0, retries = 0, health_failures = 0;
};

template <class Hw>
class hardware_source {
public:
  static constexpr int seed_retries = 128, rand_retries = 10, max_discards = 4;

  explicit hardware_source(Hw hw = {}) noexcept : hw_(hw) {}

  [[nodiscard]] bool fill(std::span<std::byte> out) noexcept {
    const bool seed = hw_.has_seed(), rand = hw_.has_rand();
    if (!seed && !rand)
      return false;
    for (std::size_t i = 0; i < out.size(); i += 8) {
      std::uint64_t v = 0;
      if (!word(seed, rand, v))
        return false;
      for (std::size_t j = 0; j < 8 && i + j < out.size(); ++j)
        out[i + j] = static_cast<std::byte>(v >> (8 * j));
    }
    return true;
  }

  [[nodiscard]] const hardware_stats& stats() const noexcept { return stats_; }
  Hw& hardware() noexcept { return hw_; }

private:
  bool word(bool seed, bool rand, std::uint64_t& v) noexcept {
    for (int discards = 0; discards <= max_discards; ++discards) {
      bool ok = false;
      for (int t = 0; seed && t < seed_retries && !ok; ++t) {
        ok = hw_.seed(v);
        if (ok) {
          ++stats_.seed_words;
        } else {
          ++stats_.retries;
          hw_.pause();
        }
      }
      for (int t = 0; rand && t < rand_retries && !ok; ++t) {
        ok = hw_.rand(v);
        if (ok)
          ++stats_.rand_words;
        else
          ++stats_.retries;
      }
      if (!ok)
        return false;
      if (v == 0 || v == ~std::uint64_t{0} || (have_last_ && v == last_)) {
        ++stats_.health_failures;
        continue;
      }
      last_ = v;
      have_last_ = true;
      return true;
    }
    return false;
  }

  Hw hw_;
  std::uint64_t last_ = 0;
  bool have_last_ = false;
  hardware_stats stats_{};
};

} // namespace vtr::random

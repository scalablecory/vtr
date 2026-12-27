// random::generator: a fast pseudo-random generator for protocol randomness (DHCP
// transaction IDs and retransmission jitter, mDNS probe delays, port offsets). SipHash-2-4
// in counter mode under a 128-bit key from an entropy source, with fast key erasure: every
// `rekey_interval` outputs the key is replaced by two outputs of the old one, so a later
// compromise of the state does not reveal earlier outputs.
//
// It is a PRF-based DRBG of modest strength (SipHash has a 128-bit key and 64-bit output);
// it is not a substitute for a vetted DRBG for long-term keys (phase 10 crypto).
#pragma once

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/random/entropy.hpp>
#include <vtr/random/siphash.hpp>

namespace vtr::random {

// Two generators with one state give the same numbers, so a generator is not copied: pass it
// by reference, `fork()` it where two are wanted, and `copy()` it to repeat what it gives.
// It moves; the one that was moved from is not to be used again, for it would repeat the
// other's numbers.
//
// It is one of the standard's uniform random bit generators, so `std::ranges::shuffle` and
// the distributions take it. What they make of its bits differs between standard libraries;
// `below` and `between` give the same everywhere.
class generator {
public:
  static constexpr std::uint64_t rekey_interval = 1u << 16;

  // There is no default constructor: a generator is always keyed by the caller.
  explicit constexpr generator(const key& k) noexcept : k_(k) {}
  // One with a secret of its own from an entropy source, also from one made on the spot:
  // `auto luck = generator::from(system_source{});`. There is none without its secret.
  // Throws: `io_failure` (`io_failure`) when the source has nothing to give.
  template <entropy_source E>
  [[nodiscard]] static generator from(E&& source) {
    return generator(make_key(source));
  }
  generator(generator&&) noexcept = default;
  generator& operator=(generator&&) noexcept = default;
  generator(const generator&) = delete; // take a generator&, or call fork() or copy()
  generator& operator=(const generator&) = delete;
  // A second one that will give the same numbers: to replay them, as in a test.
  [[nodiscard]] constexpr generator copy() const noexcept {
    generator twin(k_);
    twin.counter_ = counter_;
    return twin;
  }

  using result_type = std::uint64_t;
  // In parentheses, for windows.h has macros of these names.
  [[nodiscard]] static constexpr result_type(min)() noexcept { return 0; }
  [[nodiscard]] static constexpr result_type(max)() noexcept { return ~result_type{0}; }
  result_type operator()() noexcept { return next(); }

  std::uint64_t next() noexcept {
    if (counter_ == rekey_interval)
      rekey();
    const std::uint64_t w[1] = {counter_++};
    return siphash24_words(k_, w);
  }
  std::uint32_t next32() noexcept { return static_cast<std::uint32_t>(next() >> 32); }

  // Uniform in [0, bound) without modulo bias (Lemire's method). bound 0 returns 0.
  std::uint32_t below(std::uint32_t bound) noexcept {
    if (bound == 0)
      return 0;
    std::uint64_t m = std::uint64_t{next32()} * bound;
    auto low = static_cast<std::uint32_t>(m);
    if (low < bound) {
      const std::uint32_t threshold = (0u - bound) % bound;
      while (low < threshold) {
        m = std::uint64_t{next32()} * bound;
        low = static_cast<std::uint32_t>(m);
      }
    }
    return static_cast<std::uint32_t>(m >> 32);
  }
  // Uniform in [lo, hi] (inclusive), for every such range. `lo` when `hi` is below it: an
  // empty range is a delay without jitter, and not worth a panic. Out of line: its callers
  // set timers, and few of them can have a wide range, whose code each would hold.
  [[gnu::noinline]] std::int64_t between(std::int64_t lo, std::int64_t hi) noexcept {
    if (hi <= lo)
      return lo;
    const std::uint64_t width = static_cast<std::uint64_t>(hi) - static_cast<std::uint64_t>(lo);
    if (width < 0xffffffffu)
      return lo + static_cast<std::int64_t>(below(static_cast<std::uint32_t>(width) + 1));
    // As many bits as the width has, drawn again when they pass it: fewer than two draws on
    // average, and no 64-bit division or 128-bit product, which a 32-bit target lacks.
    const std::uint64_t mask = ~std::uint64_t{0} >> std::countl_zero(width);
    std::uint64_t drawn;
    do
      drawn = next() & mask;
    while (drawn > width);
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(lo) + drawn);
  }
  // The same numbers in the type of the ends: `between(1, 6)` is an int. Ends of two types
  // take the form above, and a fraction does not compile.
  template <std::integral T>
    requires(!std::same_as<T, bool>)
  T between(T least, T most) noexcept {
    // Unsigned 64-bit ends move down by half their range, which keeps their order.
    constexpr std::uint64_t moved =
        std::unsigned_integral<T> && sizeof(T) == 8 ? std::uint64_t{1} << 63 : 0;
    return static_cast<T>(
        static_cast<std::uint64_t>(
            between(static_cast<std::int64_t>(static_cast<std::uint64_t>(least) ^ moved),
                    static_cast<std::int64_t>(static_cast<std::uint64_t>(most) ^ moved))) ^
        moved);
  }
  template <class T, class U>
    requires(std::floating_point<T> || std::floating_point<U>)
  void between(T least, U most) = delete; // whole numbers only
  // below() for a size of 64 bits: `cards[luck.below(cards.size())]`.
  template <std::unsigned_integral T>
    requires(sizeof(T) == 8)
  T below(T bound) noexcept {
    return bound == 0 ? 0 : between(T{0}, bound - 1);
  }

  void fill(std::span<std::byte> out) noexcept {
    for (std::size_t i = 0; i < out.size(); i += 8) {
      const std::uint64_t v = next();
      for (std::size_t j = 0; j < 8 && i + j < out.size(); ++j)
        out[i + j] = static_cast<std::byte>(v >> (8 * j));
    }
  }

  // Derives an independent child generator (for a library that wants its own stream).
  generator fork() noexcept { return generator(key{next(), next()}); }

private:
  void rekey() noexcept {
    const std::uint64_t a[1] = {~std::uint64_t{0}};
    const std::uint64_t b[1] = {~std::uint64_t{1}};
    k_ = key{siphash24_words(k_, a), siphash24_words(k_, b)};
    counter_ = 0;
  }

  key k_;
  std::uint64_t counter_ = 0;
};

// Keys a generator that is there already, as an image's global one. False on source failure:
// `out` is unchanged, and must not be used. Where a throw will do, take `generator::from`.
template <entropy_source E>
[[nodiscard]] bool seed_from(E& e, generator& out) noexcept {
  key k{0, 0};
  if (!make_key(e, k))
    return false;
  out = generator(k);
  return true;
}

} // namespace vtr::random

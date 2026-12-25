// The entropy-source abstraction: something that fills a buffer with unpredictable bytes.
// Four implementations pass one contract suite (vtr/random/testing/entropy_contract.hpp):
//   - x86-64 bare metal: RDSEED with RDRAND fallback and health checks
//     (platforms/x86_64-uefi, platform::cpu_entropy)
//   - Linux: getrandom(2) (random-linux, random::getrandom_source)
//   - Windows: BCryptGenRandom (random-windows, random::bcrypt_source)
//   - simulator: a seeded, deterministic stream (random::seeded_source, used by vtr::sim)
//
// Entropy sources are slow and may fail; protocol code does not read them per packet. A
// composition reads one at start-up to key a random::generator and the per-library secrets.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vtr/core/failure.hpp>
#include <vtr/random/siphash.hpp>

namespace vtr::random {

// fill() returns false if the source could not deliver (hardware failure, health-check
// failure); the buffer contents are then unspecified and must not be used. It does not
// throw: a source whose system reports by exceptions catches them, for `entropy_ref`, the
// `make_key` with an `out` and `seed_from` are noexcept.
template <class E>
concept entropy_source = requires(std::remove_reference_t<E>& e, std::span<std::byte> out) {
  { e.fill(out) } -> std::same_as<bool>;
};

// Type-erased reference to an entropy source.
class entropy_ref {
public:
  template <entropy_source E>
    requires(!std::same_as<std::remove_cv_t<E>, entropy_ref>)
  explicit entropy_ref(E& e) noexcept
      : ctx_(&e), fn_([](void* p, std::span<std::byte> out) noexcept {
          return static_cast<E*>(p)->fill(out);
        }) {}
  [[nodiscard]] bool fill(std::span<std::byte> out) const noexcept { return fn_(ctx_, out); }

private:
  void* ctx_;
  bool (*fn_)(void*, std::span<std::byte>) noexcept;
};
static_assert(entropy_source<entropy_ref>);

// Reads a 128-bit key from `e`. False on source failure.
template <entropy_source E>
[[nodiscard]] bool make_key(E& e, key& out) noexcept {
  std::byte b[16];
  if (!e.fill(b))
    return false;
  out = key{detail::load_le64(b), detail::load_le64(b + 8)};
  return true;
}
// The same, as a value: `const auto secret = make_key(chance);`, also from a source made on
// the spot, `make_key(system_source{})`. For a program that ends without its secret; code
// that must not throw takes the form above.
// Throws: `io_failure` (`io_failure`) when the source has nothing to give.
template <entropy_source E>
[[nodiscard]] key make_key(E&& source) {
  key made{0, 0};
  if (!make_key(source, made))
    raise<io_failure>();
  return made;
}

// A deterministic source: SipHash-2-4 in counter mode under a key derived from `seed`. The
// simulator's entropy; also useful for tests and replay. Not for production secrets.
class seeded_source {
public:
  static constexpr bool predictable = true; // for random::predictable_source
  explicit constexpr seeded_source(std::uint64_t seed) noexcept
      : k_(derive(key{seed, ~seed}, 0x656e74726f7079ull)) {}
  [[nodiscard]] bool fill(std::span<std::byte> out) noexcept {
    for (std::size_t i = 0; i < out.size(); i += 8) {
      const std::uint64_t w[1] = {counter_++};
      const std::uint64_t v = siphash24_words(k_, w);
      for (std::size_t j = 0; j < 8 && i + j < out.size(); ++j)
        out[i + j] = static_cast<std::byte>(v >> (8 * j));
    }
    return true;
  }

private:
  key k_;
  std::uint64_t counter_ = 0;
};
static_assert(entropy_source<seeded_source>);

} // namespace vtr::random

// A private key that is always one (decision 0242 item 1): made from a source of chance, or
// from bytes that a program has kept, and never empty. Each scheme has a type of its own
// (`box::key`, `ed25519::key`, `ecdsa_p256_sha256::key`), so one is not taken for another.
//
//   auto key = crypto::box::key::generate(chance);      // the first time; then keep key.view()
//   auto key = crypto::box::key::from_bytes(kept);      // each time after that
//
// It is copied, by a move too, so that nothing is left empty; each copy is wiped when it dies.
// What the program keeps, and where, is the program's: whoever reads it has the key.
#pragma once

#include <cstddef>
#include <span>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/detail/declassify.hpp>
#include <vtr/crypto/error.hpp>
#include <vtr/crypto/secret.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/random/predictable.hpp>

namespace vtr::crypto {

namespace detail {
// Whether `bytes` are not all zeros, which a buffer is that nobody filled. The answer is
// public.
[[nodiscard]] inline bool any_set(std::span<const std::byte> bytes) noexcept {
  std::byte all{};
  for (const std::byte b : bytes)
    all |= b;
  bool set = all != std::byte{};
  declassify(set);
  return set;
}

// Fills `out` from `chance`. Throws: `io_failure` (`error::entropy_failure`) when it cannot
// deliver; `out` then holds anything.
template <random::entropy_source E>
void fill_or_raise(E& chance, std::span<std::byte> out) {
  random::refuse_predictable<E>();
  if (!chance.fill(out))
    raise<io_failure>(error::entropy_failure);
}
} // namespace detail

// The N bytes of a private key of `Scheme`, whose `is_key(bytes)` says which are none.
template <class Scheme, std::size_t N>
class basic_key {
public:
  static constexpr std::size_t size_bytes = N;

  // A new key. Throws: `io_failure` when `chance` cannot deliver (`error::entropy_failure`), or
  // delivers what is no key again and again (`error::retries_exhausted`).
  template <random::entropy_source E>
  [[nodiscard]] static basic_key generate(E& chance) {
    // A good source gives a key at once: bytes that are none come once in 2^32 draws.
    basic_key k;
    for (int i = 0; i < 8; ++i) {
      detail::fill_or_raise(chance, k.bytes_.view());
      if (Scheme::is_key(k.view()))
        return k;
    }
    raise<io_failure>(error::retries_exhausted);
  }

  // The key that `kept` holds, which view() gave. Throws: `invalid_argument`
  // (`error::invalid_private_key`) for another size, for zeros, and for what is no key of the
  // scheme.
  [[nodiscard]] static basic_key from_bytes(std::span<const std::byte> kept) {
    if (kept.size() != N || !Scheme::is_key(kept.template first<N>()))
      raise<invalid_argument>(error::invalid_private_key);
    basic_key k;
    k.bytes_ = secret<N>(kept.template first<N>());
    return k;
  }

  // The bytes to keep. Whoever sees them has the key.
  [[nodiscard]] std::span<const std::byte, N> view() const noexcept { return bytes_.view(); }

private:
  basic_key() noexcept = default;
  secret<N> bytes_;
};

} // namespace vtr::crypto

// SipHash-2-4 (Aumasson and Bernstein, 2012): a keyed 64-bit PRF for short inputs. Used for
// TCP initial sequence numbers (RFC 6528), RFC 6056 port selection and as the core of
// random::generator; SipHash-1-3, its reduced-round form, keys hash tables. Freestanding,
// constexpr-capable, no allocation.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::random {

// A 128-bit secret key. It has no default constructor on purpose: a config field of this
// type cannot be left out of a designated initializer, so a composition that forgets to
// supply entropy fails to compile (CLAUDE.md, "Secrets and seeds come from entropy").
struct key {
  std::uint64_t k0, k1;
  constexpr key(std::uint64_t a, std::uint64_t b) noexcept : k0(a), k1(b) {}
  friend constexpr bool operator==(const key&, const key&) noexcept = default;
};

namespace detail {
constexpr std::uint64_t rotl(std::uint64_t x, int b) noexcept { return (x << b) | (x >> (64 - b)); }

struct sip_state {
  std::uint64_t v0, v1, v2, v3;
  constexpr explicit sip_state(const key& k) noexcept
      : v0(k.k0 ^ 0x736f6d6570736575ull), v1(k.k1 ^ 0x646f72616e646f6dull),
        v2(k.k0 ^ 0x6c7967656e657261ull), v3(k.k1 ^ 0x7465646279746573ull) {}
  constexpr void round() noexcept {
    v0 += v1;
    v1 = rotl(v1, 13);
    v1 ^= v0;
    v0 = rotl(v0, 32);
    v2 += v3;
    v3 = rotl(v3, 16);
    v3 ^= v2;
    v0 += v3;
    v3 = rotl(v3, 21);
    v3 ^= v0;
    v2 += v1;
    v1 = rotl(v1, 17);
    v1 ^= v2;
    v2 = rotl(v2, 32);
  }
  constexpr void compress(std::uint64_t m) noexcept {
    v3 ^= m;
    round();
    round();
    v0 ^= m;
  }
  constexpr std::uint64_t finish(std::uint64_t last) noexcept {
    compress(last);
    v2 ^= 0xff;
    round();
    round();
    round();
    round();
    return v0 ^ v1 ^ v2 ^ v3;
  }
  // SipHash-1-3's: one round a message word, three to finish.
  constexpr void compress13(std::uint64_t m) noexcept {
    v3 ^= m;
    round();
    v0 ^= m;
  }
  constexpr std::uint64_t finish13(std::uint64_t last) noexcept {
    compress13(last);
    v2 ^= 0xff;
    round();
    round();
    round();
    return v0 ^ v1 ^ v2 ^ v3;
  }
};

constexpr std::uint64_t load_le64(const std::byte* p) noexcept {
  std::uint64_t v = 0;
  for (int i = 7; i >= 0; --i)
    v = (v << 8) | static_cast<std::uint64_t>(p[i]);
  return v;
}
} // namespace detail

// SipHash-2-4 of an arbitrary byte string.
constexpr std::uint64_t siphash24(const key& k, std::span<const std::byte> m) noexcept {
  detail::sip_state s(k);
  const std::size_t n = m.size();
  std::size_t i = 0;
  for (; i + 8 <= n; i += 8)
    s.compress(detail::load_le64(m.data() + i));
  std::uint64_t last = static_cast<std::uint64_t>(n & 0xff) << 56;
  for (std::size_t j = 0; i + j < n; ++j)
    last |= static_cast<std::uint64_t>(m[i + j]) << (8 * j);
  return s.finish(last);
}

// SipHash-2-4 of the 8 * N little-endian bytes of `words`, without building a byte array.
// Equal to siphash24() of those bytes.
template <std::size_t N>
constexpr std::uint64_t siphash24_words(const key& k, const std::uint64_t (&words)[N]) noexcept {
  detail::sip_state s(k);
  for (std::uint64_t w : words)
    s.compress(w);
  return s.finish(static_cast<std::uint64_t>((8 * N) & 0xff) << 56);
}

// SipHash-1-3 (one compression round, three finalization rounds): the reduced-round form for
// keying a hash table against collisions an outsider aims (Rust's HashMap and CPython's str
// hash use it; Linux's hsiphash is it on 64-bit), about half SipHash-2-4's cost. Not for
// secrets an outsider must not predict (ISNs, cookies): those take siphash24.
constexpr std::uint64_t siphash13(const key& secret, std::span<const std::byte> message) noexcept {
  detail::sip_state s(secret);
  const std::size_t n = message.size();
  std::size_t i = 0;
  for (; i + 8 <= n; i += 8)
    s.compress13(detail::load_le64(message.data() + i));
  std::uint64_t last = static_cast<std::uint64_t>(n & 0xff) << 56;
  for (std::size_t j = 0; i + j < n; ++j)
    last |= static_cast<std::uint64_t>(message[i + j]) << (8 * j);
  return s.finish13(last);
}

// SipHash-1-3 of the 8 * N little-endian bytes of `words` (equal to siphash13() of them).
template <std::size_t N>
constexpr std::uint64_t siphash13_words(const key& secret,
                                        const std::uint64_t (&words)[N]) noexcept {
  detail::sip_state s(secret);
  for (std::uint64_t w : words)
    s.compress13(w);
  return s.finish13(static_cast<std::uint64_t>((8 * N) & 0xff) << 56);
}

// Derives an independent subkey for one purpose (domain separation), so one secret can key
// several uses without their outputs being related.
constexpr key derive(const key& k, std::uint64_t purpose) noexcept {
  const std::uint64_t a[2] = {purpose, 0};
  const std::uint64_t b[2] = {purpose, 1};
  return {siphash24_words(k, a), siphash24_words(k, b)};
}

} // namespace vtr::random

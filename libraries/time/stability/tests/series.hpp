// The test series, generated exactly as reference.py generates them.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace stability_test {

struct splitmix {
  std::uint64_t s;
  std::uint64_t next() noexcept {
    std::uint64_t z = (s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
};

// Quadratic drift + random walk + white phase noise, integer phase units.
inline std::vector<std::int64_t> series(std::uint64_t seed, std::size_t n, std::int64_t drift,
                                        std::int64_t offset) {
  splitmix r{seed};
  std::int64_t rw = 0;
  std::vector<std::int64_t> out;
  for (std::size_t k = 0; k < n; ++k) {
    rw += static_cast<std::int64_t>(r.next() >> 54) - 512;
    const std::int64_t white = static_cast<std::int64_t>(r.next() >> 52) - 2048;
    const auto kk = static_cast<std::int64_t>(k);
    out.push_back(offset + drift * kk * kk + rw + white);
  }
  return out;
}

inline std::vector<std::int64_t> white(std::uint64_t seed, std::size_t n, unsigned shift) {
  splitmix r{seed};
  std::vector<std::int64_t> out;
  for (std::size_t k = 0; k < n; ++k)
    out.push_back(static_cast<std::int64_t>(r.next() >> shift) - (std::int64_t{1} << (63 - shift)));
  return out;
}

struct golden {
  const char* name;
  std::uint64_t m;
  const char* num;
  const char* den;
  bool exact;
};

inline constexpr golden goldens[] = {
#include "golden.inc"
};

constexpr std::size_t n = 256;
constexpr std::uint64_t tau0 = 1000;

} // namespace stability_test

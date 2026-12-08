// Contract for entropy sources (bare metal RDSEED/RDRAND, Linux getrandom, the simulator's
// seeded source). Returns nullptr on success or a description of the first violation.
//
// The statistical checks are sanity checks that catch stuck, zero or repeating outputs and
// gross bias (a broken RDRAND that returns all ones, a source that ignores its buffer); they
// are not an entropy assessment (NIST SP 800-90B), which belongs to the hardware.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/random/entropy.hpp>

namespace vtr::random::testing {

template <entropy_source E>
const char* entropy_contract(E& e) {
  // Empty and odd-sized requests.
  {
    std::byte none[1] = {std::byte{0x5a}};
    if (!e.fill(std::span<std::byte>(none, 0)))
      return "empty fill failed";
    if (none[0] != std::byte{0x5a})
      return "empty fill wrote past the buffer";
  }
  for (std::size_t n : {1u, 3u, 7u, 9u, 31u, 33u}) {
    std::byte buf[48];
    std::memset(buf, 0xa5, sizeof buf);
    if (!e.fill(std::span<std::byte>(buf, n)))
      return "fill failed";
    for (std::size_t i = n; i < sizeof buf; ++i)
      if (buf[i] != std::byte{0xa5})
        return "fill wrote past the requested size";
  }
  // 4 KiB: every byte value roughly as often as expected, bit balance, no repeated 8-byte
  // blocks, and two calls never return the same block.
  static std::byte a[4096], b[4096];
  if (!e.fill(a) || !e.fill(b))
    return "large fill failed";
  if (std::memcmp(a, b, sizeof a) == 0)
    return "two fills returned the same bytes";
  std::size_t ones = 0;
  unsigned counts[256]{};
  for (std::byte x : a) {
    ones += static_cast<std::size_t>(__builtin_popcount(std::to_integer<unsigned>(x)));
    ++counts[std::to_integer<unsigned>(x)];
  }
  // 32768 bits: mean 16384, sd 90.5; 6 sd is 543.
  if (ones < 16384 - 543 || ones > 16384 + 543)
    return "bit balance outside 6 standard deviations";
  for (unsigned c : counts) // mean 16, P(any > 48) is negligible
    if (c > 48)
      return "a byte value repeats far too often";
  for (std::size_t i = 0; i < sizeof a; i += 8)
    for (std::size_t j = i + 8; j < sizeof a; j += 8)
      if (std::memcmp(a + i, a + j, 8) == 0)
        return "repeated 8-byte block";
  // The source must actually fill: a pre-set pattern must not survive.
  std::byte z[64];
  std::memset(z, 0, sizeof z);
  if (!e.fill(z))
    return "fill failed";
  std::size_t zeros = 0;
  for (std::byte x : z)
    zeros += x == std::byte{0} ? 1 : 0;
  if (zeros > 16)
    return "fill left the buffer mostly unchanged";
  return nullptr;
}

} // namespace vtr::random::testing

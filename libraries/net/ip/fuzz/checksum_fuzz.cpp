// Differential fuzzing of the Internet checksum: the wide and SIMD (SSE2 or NEON) sums must fold to
// the same value as the two-bytes-at-a-time reference, for every starting offset (alignment), and
// when the input is summed in pieces of even length chained through `sum`, with a starting sum
// taken from the input.
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/ip/ipv4.hpp>

using namespace vtr;

namespace {
std::uint16_t fold(std::uint32_t s) { return ip::checksum_fold(s); }

void check(std::uint32_t start, std::span<const std::byte> d) {
  const std::uint16_t ref = fold(ip::detail::checksum_add_bytewise(start, d));
  if (fold(ip::detail::checksum_add_wide(start, d)) != ref)
    __builtin_trap();
#if VTR_IP_HAVE_SSE2
  if (fold(ip::detail::checksum_add_sse2(start, d)) != ref)
    __builtin_trap();
#endif
#if VTR_IP_HAVE_NEON
  if (fold(ip::detail::checksum_add_neon(start, d)) != ref)
    __builtin_trap();
#endif
  if (fold(ip::checksum_add(start, d)) != ref)
    __builtin_trap();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 4 || size > (1 << 17))
    return 0;
  // The first two bytes: a starting sum (a pseudo-header's, which stays below 2^20: the
  // contract keeps the 32-bit sum from wrapping) and a piece length.
  const std::uint32_t start = std::uint32_t{data[0]} << 12;
  const std::size_t piece = (std::size_t{data[1]} * 2) + 2; // even
  const std::span<const std::byte> d(reinterpret_cast<const std::byte*>(data + 2), size - 2);
  for (std::size_t off = 0; off < 16 && off <= d.size(); ++off)
    check(start, d.subspan(off));
  // Chained in even pieces: the same fold as the whole.
  const std::uint16_t whole = fold(ip::detail::checksum_add_bytewise(start, d));
  std::uint32_t chained = start;
  for (std::size_t at = 0; at < d.size(); at += piece)
    chained = ip::checksum_add(chained, d.subspan(at, std::min(piece, d.size() - at)));
  if (fold(chained) != whole)
    __builtin_trap();
  return 0;
}

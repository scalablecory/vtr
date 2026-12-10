// The RISC-V machine timer (privileged architecture 3.2.1; ACLINT MTIMER): a 64-bit `mtime`
// counting at a fixed rate, and a 64-bit `mtimecmp` whose interrupt (MTIP) is pending
// while mtime >= mtimecmp. On RV32 each is two 32-bit registers, low word first. Where
// they are is the board's: CLINT offsets 0xbff8 and 0x4000 on QEMU's `virt`, the SIO's
// MTIME and MTIMECMP on the RP2350. Each takes a bus at its own address.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>

namespace vtr::riscv::mtimer {

struct lo : regs::reg<0, std::uint32_t, regs::access::rw> {};
struct hi : regs::reg<4, std::uint32_t, regs::access::rw> {};

// Reads of a 64-bit counter as two words retry while the high word changes, which it
// does once in 2^32 ticks; a counter whose high word never holds still (absent, or a
// broken model) gives up after this many tries and returns the last high word with a low
// word of zero, which is no later than the true count.
inline constexpr unsigned max_tries = 4;

// mtime, consistent across a carry into the high word.
template <regs::bus B>
std::uint64_t read_time(regs::block<B>& t) noexcept {
  std::uint32_t h = t.template read<hi>().raw();
  for (unsigned i = 0; i < max_tries; ++i) {
    const std::uint32_t l = t.template read<lo>().raw();
    const std::uint32_t h2 = t.template read<hi>().raw();
    if (h2 == h)
      return (std::uint64_t{h} << 32) | l;
    h = h2;
  }
  return std::uint64_t{h} << 32;
}

// mtimecmp = when, in the order the privileged specification gives for RV32 (3.2.1): the
// low word to its maximum first, so no intermediate value is earlier than both the old
// and the new compare, then the high word, then the low word.
template <regs::bus B>
void set_compare(regs::block<B>& c, std::uint64_t when) noexcept {
  c.template write<lo>(0xffffffffu);
  c.template write<hi>(static_cast<std::uint32_t>(when >> 32));
  c.template write<lo>(static_cast<std::uint32_t>(when));
}

// No compare in this machine's lifetime: the interrupt is no longer pending.
template <regs::bus B>
void disarm(regs::block<B>& c) noexcept {
  c.template write<lo>(0xffffffffu);
  c.template write<hi>(0xffffffffu);
}

} // namespace vtr::riscv::mtimer

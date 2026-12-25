// Arm PrimeCell PL031 real-time clock (DDI 0224), over a regs bus: its seconds counter,
// read only. The counter counts seconds from what its last load set (QEMU's virt machine
// starts it at the host's UTC, its `-rtc base=utc` default; firmware that keeps UTC loads
// it so). Its owner is the firmware: nothing here writes the clock or its alarm.
#pragma once

#include <cstdint>
#include <expected>
#include <vtr/regs/regs.hpp>

namespace vtr::arm::pl031 {

struct dr : regs::reg<0x000, std::uint32_t, regs::access::ro> {}; // the count, in seconds
struct cr : regs::reg<0x00c, std::uint32_t, regs::access::rw> {};
using start = regs::field<cr, 0, 1>; // RTCStart: the counter runs
// The peripheral's identification (DDI 0224 3.3.9): part number 0x031, designer Arm (0x41).
struct periph_id0 : regs::reg<0xfe0, std::uint32_t, regs::access::ro> {};
struct periph_id1 : regs::reg<0xfe4, std::uint32_t, regs::access::ro> {};
inline constexpr std::uint32_t id0 = 0x31, id1 = 0x10;

// Why read_seconds gives no count.
enum class absent : std::uint8_t {
  not_pl031, // the identification registers name another part
  stopped,   // RTCStart is clear: the counter is not running, its value means nothing
};

// What happened, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(absent why) noexcept {
  switch (why) {
  case absent::not_pl031:
    return "there is no clock of this kind at this address";
  case absent::stopped:
    return "the clock is not running: nobody has set it";
  }
  return "unknown error";
}

// The counter now, from the PL031 at `rtc` (a regs::block).
template <class Block>
std::expected<std::uint32_t, absent> read_seconds(Block& rtc) noexcept {
  if ((rtc.template read<periph_id0>().raw() & 0xff) != id0 ||
      (rtc.template read<periph_id1>().raw() & 0xff) != id1)
    return std::unexpected(absent::not_pl031);
  if (rtc.template get<start>() == 0)
    return std::unexpected(absent::stopped);
  return rtc.template read<dr>().raw();
}

} // namespace vtr::arm::pl031

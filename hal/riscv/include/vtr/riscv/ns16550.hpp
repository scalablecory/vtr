// NS16550A-compatible UART transmit side, over a regs bus with byte-wide registers one
// byte apart (register shift 0): the console of QEMU's riscv `virt` board. init programs
// the divisor latch, 8N1 and the FIFOs, with every interrupt off (the console polls).
// Offsets 0 and 1 are the divisor latch while LCR.DLAB is set and THR/IER otherwise; they
// are one register each here, as the bus sees them.
#pragma once

#include <cstdint>
#include <vtr/regs/regs.hpp>

namespace vtr::riscv::ns16550 {

struct thr_dll : regs::reg<0, std::uint8_t, regs::access::rw> {}; // THR, or DLL with DLAB
struct ier_dlm : regs::reg<1, std::uint8_t, regs::access::rw> {}; // IER, or DLM with DLAB
struct fcr : regs::reg<2, std::uint8_t, regs::access::wo> {};
struct lcr : regs::reg<3, std::uint8_t, regs::access::rw> {};
// LSR: reading clears its receive error bits (OE, PE, FE, BI), which nothing here uses;
// the transmit-empty bit has no side effect.
struct lsr : regs::reg<5, std::uint8_t, regs::access::ro> {};
using thr_empty = regs::field<lsr, 5, 1, regs::access::ro>;

inline constexpr std::uint8_t lcr_8n1 = 0x03, lcr_dlab = 0x80;
inline constexpr std::uint8_t fcr_enable_and_clear = 0x07;

// Polls on a full holding register are bounded, as on the CMSDK UART: a UART that never
// drains drops characters instead of hanging the machine.
inline constexpr unsigned max_polls = 100000;

template <regs::bus B>
class uart {
public:
  explicit uart(B bus) noexcept : r_(bus) {}
  // `divisor` = UART clock / (16 * baud rate), at least 1.
  void init(std::uint16_t divisor) noexcept {
    if (divisor == 0)
      divisor = 1;
    r_.template write<ier_dlm>(0); // interrupts off (DLAB is clear after reset)
    r_.template write<lcr>(lcr_dlab);
    r_.template write<thr_dll>(static_cast<std::uint8_t>(divisor & 0xff));
    r_.template write<ier_dlm>(static_cast<std::uint8_t>(divisor >> 8));
    r_.template write<lcr>(lcr_8n1);
    r_.template write<ier_dlm>(0);
    r_.template write<fcr>(fcr_enable_and_clear);
  }
  // Whether the transmitter takes a character now, and the write for a caller that knows it
  // does: for a writer with a wait of its own (a console's machine::serial_line).
  [[nodiscard]] bool room() noexcept {
    return r_.template read<lsr>().template get<thr_empty>() != 0;
  }
  void send(char byte) noexcept { r_.template write<thr_dll>(static_cast<std::uint8_t>(byte)); }
  // Waits for room, for each character anew. True if the character went into the
  // transmitter.
  bool put(char c) noexcept {
    for (unsigned i = 0; !room(); ++i)
      if (i == max_polls) {
        ++dropped_;
        return false;
      }
    send(c);
    return true;
  }
  [[nodiscard]] std::uint32_t dropped() const noexcept { return dropped_; }

private:
  regs::block<B> r_;
  std::uint32_t dropped_ = 0;
};

} // namespace vtr::riscv::ns16550

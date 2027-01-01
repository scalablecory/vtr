// A register model of an SD Host Controller (SD Host Controller Simplified Specification 4.20) with
// one slot, programmed I/O and ADMA2, for the driver's tests and a program's own. Not for images.
// It has the registers as a regs::sim_space of 32-bit words (an 8- or 16-bit access is a recorded
// fault, as the BCM2835's Arasan core drops them), with the side effects the driver relies on:
//  - Software Reset (0x2c byte 3) clears itself at once (never with `reset_sticks`) and
//    resets what it names; Internal Clock Stable follows Internal Clock Enable (never
//    with `clock_never_stable`);
//  - a write of the Command register (0x0c high half) starts the command on the attached
//    card model in the slot (sd::testing::sim_card): Command Inhibit (CMD) is set until the
//    model's next step(), which latches the response (R2 stored as register bits [127:8]
//    in [119:0], 2.2.7) and Command Complete, or a command timeout, CRC, end-bit or index
//    error;
//  - data: Buffer Read Ready when a block came from the card (512 bytes in the buffer,
//    read out as 128 words), Buffer Write Ready when the buffer is empty for the next
//    block, Transfer Complete after the last block (Block Count Enable) and at the end
//    of an R1b command's busy; data CRC and data timeout errors from the card's faults;
//    a card that holds its data line on its own, without an interrupt (hold_busy);
//  - Normal and Error Interrupt Status latch only what Status Enable allows and clear by
//    writing 1; the Error Interrupt summary bit is the OR of the error bits.
// Every rule the driver breaks is recorded in `violations`: a command written while Command Inhibit
// is set, or with data while Command Inhibit (DAT) is set; a command while the bus is unpowered or
// the SD clock is off; the buffer read or written when it is not ready, or past a block; a response
// type, CRC check or index check that does not fit the command (R2: 136 bits, no index check; R3:
// no CRC or index check; R1b: busy); a block size other than the memory card's (512, 64 for a
// switch status); High Speed Enable changed while the SD clock runs; and with `loses_close_writes`,
// as the BCM2835's core does, Host Control or Clock Control written twice with fewer than
// `crossing_accesses` register accesses between, which stand for the time that this core needs. A
// memory card is told the clock and the timing it is run at, and checks them against its speed
// (sim_card).
//
// With an SDIO card in the slot (sim_sdhci<sdio::testing::sim_io_card>): blocks of 1
// to 512 bytes, whose last word is read with a value of its own in its spare bytes; a CMD53
// that the card refuses in R5 leaves the DAT line active, with no data and no timeout; and
// the card interrupt (2.2.17, bit 8), which is the card's level and not a latch: a write
// does not clear it, its status enable drops it, and with four data lines it is there only
// while the SD clock runs and no data moves.
//
// ADMA2 (1.13), where the capabilities have it and `memory` is set: a command with DMA Enable
// and 32-bit ADMA2 selected moves a block a step() by the descriptors at the ADMA System
// Address (tran, link and nop lines), through `memory` only. The block count goes down to 0
// (2.2.3). An invalid line, or a table that ends before the transfer (length mismatch), or an
// address `memory` does not have, is an ADMA error with the ADMA Error Status (2.2.30). More
// violations: DMA with another selection, a table or data address that is not a multiple of 4,
// a table that goes on after the transfer, and, with VTR_BARRIER_TRACE, a command that starts
// DMA with no store barrier before it. With `resets_stick` a software reset does nothing, and
// the DMA runs on. Not modelled: SDMA, 64-bit descriptors, the DMA interrupt.
//
// Written from the SD Host Controller specification; it encodes the same reading of the
// specification as the driver, so QEMU's sdhci (raspi3b, sdhci-pci: kernel_sd_raspi3b_qemu)
// is the independent check. No Pi has been one yet.
#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/barrier/dma.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/regs/sim.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sdhci/sdhci.hpp>
#include <vtr/sdhci/testing/bounce_dma.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sdhci::testing {

// How the simulated controller is built, and the faults it has.
struct sim_options {
  std::uint32_t version = bits::spec_v3;                 // Specification Version Number
  std::uint32_t capabilities = (100u << 8) | (1u << 24); // 100 MHz base, 3.3 V
  std::uint32_t base_clock_hz = 0;                       // where the capabilities do not say
  bool reset_sticks = false;
  bool clock_never_stable = false;
  bool inhibit_sticks = false;     // Command Inhibit (CMD) never clears
  bool loses_close_writes = false; // the BCM2835's core, for a host<bcm2835_emmc<...>>
};

// Register accesses in 10 us, at a tenth of a microsecond each.
inline constexpr std::uint64_t crossing_accesses = 100;

// See the header comment.
template <class Card = sd::testing::sim_card>
class sim_sdhci {
  using self = sim_sdhci;

public:
  using space = regs::sim_space<22>;
  using options = sim_options;
  static constexpr bool memory_card = std::is_same_v<Card, sd::testing::sim_card>;

  explicit sim_sdhci(Card& card, options chosen = {}) : card_(&card), o_(chosen) { declare(); }
  sim_sdhci(const sim_sdhci&) = delete;
  sim_sdhci& operator=(const sim_sdhci&) = delete;

  space s;
  std::vector<const char*> violations;
  bool inserted = true;
  bool locked = false; // the card's lock switch, with a wire for it
  // A controller that ends the next data transfer after this many blocks with Transfer
  // Complete and no error (a fault the driver must not take as success); -1: never.
  int end_transfer_after = -1;
  unsigned commands = 0, resets = 0, blocks = 0;
  bounce_dma* memory = nullptr;  // what ADMA2 reaches
  bool resets_stick = false;     // from now on a software reset does nothing and never ends
  bool break_next_table = false; // the next transfer's first line loses its Valid bit
  unsigned dma_blocks = 0;       // blocks moved by ADMA2

  typename space::bus_type bus() noexcept { return s.bus(); }
  // The interrupt line: a status bit whose signal is enabled.
  bool irq() const noexcept { return (status() & s.peek(reg::signal_enable::offset)) != 0; }
  void remove_card();
  std::uint32_t clock_divider() const noexcept;
  std::uint32_t clock_hz() const noexcept;
  bool high_speed() const noexcept { return high_speed_; }
  // The card holds DAT0 until `clock` says `end`, and nothing tells that it let go: Command
  // Inhibit (DAT) is clear at the next look.
  void hold_busy(time::clock_ref clock, time::instant end) noexcept {
    holder_ = clock;
    held_until_ = end;
  }
  // Command Inhibit (DAT): a data transfer or a busy the controller still runs.
  bool dat_busy() const noexcept {
    return dat_active_ || busy_end_ || (holder_ && holder_->now() < held_until_);
  }
  bool four_bit() const noexcept;

  // One action of the controller: a pending command answered, a block moved, a busy
  // ended. True if anything happened.
  bool step();

private:
  // One block of a transfer that DMA moves.
  void dma_block();
  // Moves the block's bytes by the descriptors; false: an ADMA error ended the transfer.
  bool dma_move(std::span<std::byte> part);
  // Fetches lines up to the next one that moves data.
  bool next_piece();
  bool adma_error(std::uint32_t where);
  void start_dma();

  std::uint32_t status() const noexcept;
  // The card interrupt's flag: the card's level where the controller looks at it.
  bool card_interrupt() const noexcept;
  void latch(std::uint32_t b) noexcept;

  void declare();

  static std::uint64_t on_status(void* ctx, space::slot&) noexcept;
  static std::uint64_t on_present(void* ctx, space::slot&) noexcept;
  static void on_block(void* ctx, space::slot&, std::uint64_t) noexcept;
  // Host Control or Clock Control written; `last`: the register accesses there were at the
  // write before.
  void written_after(std::uint64_t& last);
  static void on_host_control(void* ctx, space::slot&, std::uint64_t w) noexcept;
  static void on_clock(void* ctx, space::slot& sl, std::uint64_t w) noexcept;
  void reset_everything();

  static void on_command(void* ctx, space::slot& sl, std::uint64_t w) noexcept;

  // What the command's response is (4.9; SDIO 4.2 and 5) and so how it must be programmed.
  sd::response_type fitting(std::uint8_t index) const;

  void run_command();

  static std::uint64_t on_data_read(void* ctx, space::slot&) noexcept;
  static void on_data_write(void* ctx, space::slot&, std::uint64_t w) noexcept;

  // The `end_transfer_after` fault, once.
  bool ends_early() noexcept;
  void end_data(std::uint32_t err);

  Card* card_;
  options o_;
  std::uint32_t size_ = 512; // the running transfer's block size
  std::uint32_t cmd_ = 0;
  bool pending_cmd_ = false, busy_end_ = false, dat_active_ = false, reading_ = false;
  bool buf_ready_ = false, buf_full_ = false;
  bool high_speed_ = false;                          // Host Control 1's High Speed Enable
  std::uint64_t host_control_at_ = 0, clock_at_ = 0; // when each was last written, in accesses
  std::uint32_t want_blocks_ = 0, done_blocks_ = 0, at_ = 0;
  std::array<std::byte, 512> buf_{};
  // The running transfer's ADMA2: the next line, and what is left of the last one's piece.
  bool dma_ = false, last_piece_ = false;
  std::uint64_t line_at_ = 0, piece_at_ = 0;
  std::uint32_t piece_left_ = 0;
  std::optional<time::clock_ref> holder_; // hold_busy's clock and its end
  time::instant held_until_{};
#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check command_check_;
#endif
};

} // namespace vtr::sdhci::testing

#include <vtr/sdhci/testing/detail/sim_sdhci_impl.hpp> // IWYU pragma: export

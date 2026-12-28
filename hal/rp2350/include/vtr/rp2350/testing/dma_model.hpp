// The DMA controller (datasheet 12.6) for the driver's tests: 16 channels with alias 0's
// registers, AL1_CTRL and alias 3's count and read address, INTR, INTE0 and INTS0,
// MULTI_CHAN_TRIGGER and CHAN_ABORT; SRAM at 0x20000000, and the test's own memory where
// `address_of` puts it; peripheral registers reached through ports (the SPI and PIO models'
// buses, and the DMA's own) and paced by DREQ functions the test supplies. Not for images.
//
// Time passes in steps: each read of the DMA's registers is one step, and `step(n)`
// runs more. In a step each running channel whose DREQ is asserted (its TREQ_SEL 63:
// always) makes one transfer (a level-sensitive simplification of 12.6.4.2's credits),
// and `on_step` runs (the peripherals' own time). A read or write outside SRAM and the
// ports is a bus error: the channel halts with READ_ERROR or WRITE_ERROR, raises INTR,
// and does not chain (12.6.7.1).
//
// The abort (12.6.8.3) takes `abort_steps` steps; BUSY drops `busy_lead` steps before
// CHAN_ABORT clears (a restart then is ignored and counted as `abort_triggers`). RP2350-E5 is
// modelled: as the abort ends, the channel that last completed a write fires its CHAIN_TO, and a
// trigger in the abort's last step (the channel inactive and enabled) completes with a zero count,
// raising INTR and firing CHAIN_TO, without transferring anything.
//
// Misuse is counted, not obeyed: a channel's registers written while it runs (`live`),
// a trigger of a channel halted on an error (`refused`), an abort of an enabled channel
// (`abort_enabled`), unaligned addresses, other aliases (`unsupported`).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
#include <vtr/barrier/dma.hpp>
#include <vtr/rp2350/dma.hpp>
#include <vtr/rp2350/testing/model_bus.hpp>

namespace vtr::rp2350::testing {

// The DMA block and the SRAM it copies in: `s.bus()` is the driver's bus.
class dma_model {
public:
  using sp = space<16 * 7 + 6>;
  sp s; // the block's registers
  static constexpr std::uint32_t sram_base = 0x20000000, sram_size = 0x10000;
  std::vector<std::uint8_t> sram = std::vector<std::uint8_t>(sram_size);
  // Peripheral registers at [base, base + size), read and written by the functions.
  struct port {
    std::uint32_t base, size;
    std::function<std::uint32_t(std::uint32_t)> read;        // offset
    std::function<void(std::uint32_t, std::uint32_t)> write; // offset, value
  };
  std::vector<port> ports;
  // Gives `size` bytes of the program's own memory an address on the chip's bus, which it keeps.
  // The channels read there what the bytes are at that moment, so a sanitizer sees a read of
  // memory that is gone. Its alignment is kept, to a word.
  [[nodiscard]] std::uint32_t address_of(const void* memory, std::size_t size);
  std::array<std::function<bool()>, 64> dreqs{}; // empty: never asserted (63: always)
  std::function<void()> on_step;
  unsigned abort_steps = 6;
  unsigned start_steps = 0; // from a channel's trigger to its first transfer
  // By how many transfers READ_ADDR is ahead after an abort of a channel that ran: what the data
  // sheet does not exclude.
  unsigned read_ahead = 0;
  unsigned busy_lead = 2; // BUSY reads low for the abort's last `busy_lead` steps
  unsigned bandwidth = 0; // transfers a step across all channels (0: no limit)
  unsigned live = 0, refused = 0, unaligned = 0, unsupported = 0, abort_triggers = 0;
  unsigned abort_enabled = 0; // channels aborted with EN set, against RP2350-E5's workaround
  // Channels enabled on an address that the processor wrote with no store barrier since the last
  // (vtr/barrier/dma.hpp), so that what is there may come later: only with VTR_BARRIER_TRACE.
  unsigned unordered = 0;
  std::array<unsigned, 16> completions{}, triggers{};
  std::uint64_t steps = 0;

  dma_model();
  dma_model(const dma_model&) = delete;
  dma_model& operator=(const dma_model&) = delete;

  void step(unsigned count = 1) {
    for (unsigned i = 0; i < count; ++i)
      step1();
  }
  [[nodiscard]] bool busy(unsigned channel_index) const noexcept { return ch_[channel_index].busy; }
  // Whether any channel has something to do, or an abort.
  [[nodiscard]] bool active() const noexcept;
  [[nodiscard]] std::uint32_t intr() const noexcept { return intr_; }
  // The channels that hold the line DMA_IRQ_0 up.
  [[nodiscard]] std::uint32_t pending() const noexcept {
    return intr_ & static_cast<std::uint32_t>(s.peek(dma_regs::inte0));
  }
  // What a reset of the block leaves: nothing runs, and every register is as at power-on.
  void reset() noexcept;
  [[nodiscard]] std::uint32_t write_addr(unsigned channel_index) const noexcept {
    return ch_[channel_index].write;
  }
  // A bus error on the channel's next transfer (as if its address were forbidden).
  void fail_next(unsigned channel_index, bool on_read) noexcept {
    ch_[channel_index].inject = on_read ? 1 : 2;
  }
  std::uint8_t* mem(std::uint32_t addr) noexcept { return &sram[addr - sram_base]; }

private:
  struct channel {
    std::uint32_t read = 0, write = 0, count = 0, reload = 0, ctrl = 0;
    bool busy = false, read_error = false, write_error = false;
    unsigned aborting = 0, starting = 0; // steps that are left
    bool late_trigger = false;           // triggered in its abort's last step (RP2350-E5)
    int inject = 0;
    bool told = false; // the processor gave it an address, and has not enabled it since
  };
  // The program's memory on the bus, in the order of the addresses.
  struct window {
    const std::uint8_t* bytes;
    std::uint32_t base, size;
  };
  static constexpr std::uint32_t window_base = 0x21000000;
  std::vector<window> windows_;
  std::array<channel, 16> ch_{};
  std::uint32_t intr_ = 0, abort_ = 0;
  int last_writer_ = -1; // the channel that last completed a write
  unsigned rr_ = 0;      // the low-priority channel served first in the next step

#if defined(VTR_BARRIER_TRACE)
  barrier::doorbell_check order_{};
#endif

  static dma_model& self(void* c) noexcept { return *static_cast<dma_model*>(c); }

  void trigger(unsigned c);
  void complete(unsigned c);
  bool bus_read(std::uint32_t a, unsigned size, std::uint32_t& v);
  bool bus_write(std::uint32_t a, unsigned size, std::uint32_t v);
  static std::uint32_t advance(std::uint32_t a, unsigned size, bool incr, unsigned ring_bits);
  void transfer(unsigned c);
  void halt(unsigned c, bool on_read);
  void step1();
  bool serve(unsigned c);
  void end_abort(unsigned c);

  static unsigned chan_of(std::uint32_t off) noexcept { return off / dma_regs::ch_stride; }
  static std::uint64_t r_ch(void* c, sp::slot& sl) noexcept;
  static void w_ch(void* c, sp::slot& sl, std::uint64_t written) noexcept;
  void write_ctrl(unsigned c, std::uint32_t v, bool triggers_it);
  static std::uint64_t r_intr(void* c, sp::slot&) noexcept;
  static std::uint64_t r_ints(void* c, sp::slot&) noexcept { return self(c).pending(); }
  static void w_intr(void* c, sp::slot&, std::uint64_t v) noexcept;
  static void w_multi(void* c, sp::slot&, std::uint64_t v) noexcept;
  static std::uint64_t r_abort(void* c, sp::slot&) noexcept;
  static void w_abort(void* c, sp::slot&, std::uint64_t v) noexcept;
};

} // namespace vtr::rp2350::testing

#include <vtr/rp2350/testing/detail/dma_model_impl.hpp> // IWYU pragma: export

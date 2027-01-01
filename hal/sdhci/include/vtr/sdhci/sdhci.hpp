// A driver for an SD Host Controller (SD Association, SD Host Controller Simplified
// Specification version 4.20; decision 0080) as an sd::host_controller
// (libraries/storage/sd): the Arasan controller of the BCM2835/6/7 (`brcm,bcm2835-sdhci`,
// the "EMMC" block of the Raspberry Pi 1 to 3, Zero and Zero 2 W), QEMU's raspi3b and
// sdhci-pci. Programmed I/O through the buffer data port, or ADMA2 with the bus of adma2.hpp;
// no SDMA.
//
// Every access is 32 bits wide: the BCM2835's Arasan core drops 8- and 16-bit writes (the
// Linux bcm2835 drivers shadow them), so the 16-bit registers are written in pairs
// (Block Size with Block Count, Transfer Mode with Command: one write starts the command)
// and the 8-bit ones by read-modify-write of their word, with the self-clearing and
// write-1-to-clear bits of the word written as 0.
//
// One request runs at a time (sd.hpp): poll() looks at the interrupt status and moves the
// request on: the command's completion and response (an R2 response is shifted to the
// register's numbering), then one block per Buffer Read Ready or Buffer Write Ready, then
// Transfer Complete (also the end of an R1b command's busy). A command or data error
// resets the CMD and DAT lines (a bounded wait) and completes the request with the error
// mapped as sd.hpp says. A canceled request is stopped the same way. Interrupts only wake
// the core: a composition binds the line and calls poll() (the status enables are on, the
// signal enables too, so a level line asserts while anything is pending).
//
// Bounded waits: the software resets and the internal clock's stability are polled at most
// `reset_polls` times; a command waits for the inhibit bits to clear at most
// `inhibit_limit` (750 ms, by the clock init() is given: longer than the 500 ms an SDXC
// card may stay busy after a write, shorter than sd::card's command limit) before it fails
// with io_failure, however often poll() runs.
//
// A host that is not running (before init(), after shutdown()) completes every request
// it is given with closed, from its next poll(), so a submitter is never left waiting.
//
// The bodies of host's operations are in detail/sdhci_impl.hpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/io/error.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/sd/sd.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sdhci {

inline constexpr std::uint32_t reset_polls = 100'000;
inline constexpr time::duration inhibit_limit = time::milliseconds(750);
// How long a host<bcm2835_emmc<B>> waits after each write to Host Control or Clock Control: for
// this many SD clocks, and for crossing_time at least, which also covers a clock that is off; or
// for crossing_polls reads, if the clock that init() was given stands still.
inline constexpr std::uint32_t crossing_clocks = 4;
inline constexpr time::duration crossing_time = time::microseconds(10);
inline constexpr std::uint32_t crossing_polls = 4000;

namespace reg {
using regs::access;
// The 32-bit words of the register map (2.1); the 8- and 16-bit registers inside each
// are named in `bits`.
struct argument2 : regs::reg<0x00, std::uint32_t, access::rw> {};
struct block : regs::reg<0x04, std::uint32_t, access::rw> {}; // block size, block count
struct argument : regs::reg<0x08, std::uint32_t, access::rw> {};
struct command : regs::reg<0x0c, std::uint32_t, access::rw> {}; // transfer mode, command
struct response0 : regs::reg<0x10, std::uint32_t, access::ro> {};
struct response1 : regs::reg<0x14, std::uint32_t, access::ro> {};
struct response2 : regs::reg<0x18, std::uint32_t, access::ro> {};
struct response3 : regs::reg<0x1c, std::uint32_t, access::ro> {};
struct data : regs::reg<0x20, std::uint32_t, access::rw> {}; // buffer data port
struct present : regs::reg<0x24, std::uint32_t, access::ro> {};
struct host_control : regs::reg<0x28, std::uint32_t, access::rw> {};     // HC1, power, gap, wakeup
struct clock_control : regs::reg<0x2c, std::uint32_t, access::rw> {};    // clock, timeout, reset
struct interrupt_status : regs::reg<0x30, std::uint32_t, access::rw> {}; // normal, error (W1C)
struct interrupt_enable : regs::reg<0x34, std::uint32_t, access::rw> {};
struct signal_enable : regs::reg<0x38, std::uint32_t, access::rw> {};
struct host_control2 : regs::reg<0x3c, std::uint32_t, access::rw> {}; // auto CMD error, HC2
struct capabilities : regs::reg<0x40, std::uint32_t, access::ro> {};
struct capabilities1 : regs::reg<0x44, std::uint32_t, access::ro> {};
struct adma_error : regs::reg<0x54, std::uint32_t, access::ro> {};   // where an ADMA error arose
struct adma_address : regs::reg<0x58, std::uint32_t, access::rw> {}; // the descriptor table
struct version : regs::reg<0xfc, std::uint32_t, access::ro> {};      // slot status, version
} // namespace reg

namespace bits {
// Transfer Mode (low half of 0x0c) and Command (high half).
inline constexpr std::uint32_t tm_dma_enable = 1u << 0, tm_block_count_enable = 1u << 1,
                               tm_read = 1u << 4, tm_multi_block = 1u << 5;
inline constexpr std::uint32_t cmd_resp_none = 0u << 16, cmd_resp_136 = 1u << 16,
                               cmd_resp_48 = 2u << 16, cmd_resp_48_busy = 3u << 16,
                               cmd_crc_check = 1u << 19, cmd_index_check = 1u << 20,
                               cmd_data_present = 1u << 21, cmd_index_shift = 24;
// Present State.
inline constexpr std::uint32_t ps_cmd_inhibit = 1u << 0, ps_dat_inhibit = 1u << 1,
                               ps_buffer_write = 1u << 10, ps_buffer_read = 1u << 11,
                               ps_card_inserted = 1u << 16, ps_write_enabled = 1u << 19;
// Host Control 1 (byte 0 of 0x28) and Power Control (byte 1).
inline constexpr std::uint32_t hc_4bit = 1u << 1, hc_high_speed = 1u << 2, hc_dma_mask = 3u << 3,
                               hc_dma_adma2 = 2u << 3, // with 32-bit descriptors
    pc_power_on = 1u << 8, pc_volt_33 = 7u << 9;
// Clock Control (low half of 0x2c), Timeout Control (byte 2), Software Reset (byte 3).
inline constexpr std::uint32_t cc_internal_enable = 1u << 0, cc_internal_stable = 1u << 1,
                               cc_sd_enable = 1u << 2, cc_divider_hi_shift = 6,
                               cc_divider_lo_shift = 8, timeout_shift = 16, reset_all = 1u << 24,
                               reset_cmd = 1u << 25, reset_dat = 1u << 26;
// Normal Interrupt Status (low half of 0x30) and Error Interrupt Status (high half).
inline constexpr std::uint32_t int_cmd_complete = 1u << 0, int_transfer_complete = 1u << 1,
                               int_buffer_write = 1u << 4, int_buffer_read = 1u << 5,
                               int_card_insert = 1u << 6, int_card_remove = 1u << 7,
                               int_error = 1u << 15;
inline constexpr std::uint32_t err_cmd_timeout = 1u << 16, err_cmd_crc = 1u << 17,
                               err_cmd_end_bit = 1u << 18, err_cmd_index = 1u << 19,
                               err_data_timeout = 1u << 20, err_data_crc = 1u << 21,
                               err_data_end_bit = 1u << 22, err_current = 1u << 23,
                               err_auto_cmd = 1u << 24, err_adma = 1u << 25;
inline constexpr std::uint32_t err_cmd =
    err_cmd_timeout | err_cmd_crc | err_cmd_end_bit | err_cmd_index;
inline constexpr std::uint32_t err_data = err_data_timeout | err_data_crc | err_data_end_bit;
inline constexpr std::uint32_t err_all = 0xffffu << 16;
// What the driver enables (status and signal): command and transfer completion, the
// buffer, card insertion and removal, every error.
inline constexpr std::uint32_t int_used = int_cmd_complete | int_transfer_complete |
                                          int_buffer_write | int_buffer_read | int_card_insert |
                                          int_card_remove | err_all;
// Capabilities (0x40).
inline constexpr std::uint32_t cap_base_clock_shift = 8, cap_base_clock_mask_v3 = 0xff,
                               cap_base_clock_mask_v2 = 0x3f, cap_adma2 = 1u << 19,
                               cap_high_speed = 1u << 21, cap_volt_33 = 1u << 24;
// Host Controller Version (high half of 0xfc), Specification Version Number.
inline constexpr std::uint32_t version_shift = 16, version_mask = 0xff;
inline constexpr std::uint32_t spec_v3 = 2; // 3.00
// Only with an sdio_slot: the card interrupt's flag, which follows the card and which no
// write clears (2.2.17), and the command and R5 flags of a CMD53 that moves no data. The
// last two are mirrored in libraries/storage/sdio/include/vtr/sdio/protocol.hpp
// (cmd::io_rw_extended, flag::failures): change both.
inline constexpr std::uint32_t int_card = 1u << 8;
inline constexpr std::uint8_t sdio_transfer = 53;
inline constexpr std::uint32_t sdio_failures = 1u << 11 | 1u << 9 | 1u << 8;
} // namespace bits

// The registers of a controller with an SDIO card: host<sdio_slot<B>> is a host<B> that is
// also an sdio::host_controller (libraries/storage/sdio, decision 0219). It has the card's
// interrupt, takes blocks of any size, and ends a CMD53 that the card refuses in its R5 at
// the response. A host<B> has none of it.
template <regs::bus B>
struct sdio_slot : B {
  using sdio_card = void; // what host looks for
  constexpr sdio_slot() noexcept = default;
  constexpr sdio_slot(B registers) noexcept : B(registers) {}
};

// The registers of the BCM2835/6/7's controller (the "EMMC" block of the Raspberry Pi 1 to 3, Zero
// and Zero 2 W), which can lose a write that follows another one to the same register within two SD
// clocks (Linux's drivers/mmc/host/sdhci-iproc.c, bcm2835 variant): 5 us at the 400 kHz a card is
// met at. host<bcm2835_emmc<B>> waits after each write to Host Control and Clock Control, for four
// SD clocks as Linux does (crossing_time at least). It holds the core meanwhile: in init, the clock
// and width calls, shutdown, and once for the line reset after a request that failed or was
// canceled. A transfer that goes well has no such wait. A host<B> has none of it, and nothing can
// tell a program that left the name out. Goes inside the other two: sdio_slot<bcm2835_emmc<B>>.
template <regs::bus B>
struct bcm2835_emmc : B {
  using loses_close_writes = void; // what host looks for
  constexpr bcm2835_emmc() noexcept = default;
  constexpr bcm2835_emmc(B registers) noexcept : B(registers) {}
};

// What a host with no DMA keeps for it.
struct no_dma {};
// What a host<B> keeps for its DMA: no_dma, or
template <class B>
struct dma_engine_of {
  using type = no_dma;
};
// the `dma_engine` of a bus that has one (adma2.hpp).
template <class B>
  requires requires { typename B::dma_engine; }
struct dma_engine_of<B> {
  using type = typename B::dma_engine;
};

enum class init_error : std::uint8_t {
  reset_timeout, // the software reset did not finish
  no_clock,      // no base clock (neither the capabilities nor the caller give one)
  unsupported,   // the controller cannot supply 3.3 V
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(init_error why) noexcept {
  switch (why) {
  case init_error::reset_timeout:
    return "the card slot's controller does not come out of its reset";
  case init_error::no_clock:
    return "the speed of the card slot's clock is not known: the program has to give it";
  case init_error::unsupported:
    return "the card slot cannot supply 3.3 V";
  }
  return "unknown error";
}
// For an object that throws them (raspberry-pi's card_slot).
constexpr vtr::errc to_errc(init_error why) noexcept {
  return why == init_error::reset_timeout ? vtr::errc::timed_out : vtr::errc::unsupported;
}
inline constexpr vtr::error_domain init_error_domain{
    "sdhci start",
    [](std::uint16_t why) noexcept { return describe(static_cast<init_error>(why)); }};
constexpr const vtr::error_domain& domain_of(init_error) noexcept { return init_error_domain; }

struct options {
  std::uint32_t base_clock_hz = 0; // 0: from the capabilities (the BCM2835's come from the tree)
  bool card_detect_broken = false; // the slot's card detect is not wired (the BCM2835's)
};

struct host_stats {
  std::uint64_t commands = 0, data_blocks = 0;
  std::uint64_t command_timeouts = 0, command_errors = 0; // CRC, end bit, index
  std::uint64_t data_timeouts = 0, data_errors = 0;       // CRC, end bit
  std::uint64_t other_errors = 0;                         // current limit, ADMA, ...
  std::uint64_t cancels = 0, line_resets = 0, reset_timeouts = 0, inhibit_timeouts = 0;
  std::uint64_t removals = 0; // requests failed with no card in the slot
  std::uint64_t stray = 0;    // buffer or completion interrupts with nothing to do
};

template <regs::bus B>
class host {
public:
  static constexpr bool takes_sdio = requires { typename B::sdio_card; };
  static constexpr bool takes_dma = requires { typename B::dma_engine; };
  static constexpr bool writes_apart = requires { typename B::loses_close_writes; };

  host() noexcept = default;
  host(const host&) = delete;
  host& operator=(const host&) = delete;
  ~host() { shutdown(); }

  // Resets the controller (Software Reset for All), powers the bus at 3.3 V, enables the
  // interrupts it uses and sets the identification clock. `bus`: the controller's 256
  // bytes of registers; `clock`: what the inhibit wait is timed by (it stays valid while
  // the host runs).
  std::expected<void, init_error> init(B bus, time::clock_ref clock, options o = {}) noexcept;

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] const host_stats& stats() const noexcept { return stats_; }
  // With an adma2 bus: its adma2_stats.
  [[nodiscard]] const auto& dma_stats() const noexcept
    requires takes_dma
  {
    return dma_.stats;
  }
  [[nodiscard]] std::uint32_t base_clock() const noexcept { return base_hz_; }
  [[nodiscard]] std::uint32_t spec_version() const noexcept { return version_; }

  // --- sd::host_controller -------------------------------------------------------------
  bool card_present() const noexcept {
    if (!ready_)
      return false;
    if (o_.card_detect_broken)
      return true;
    return (r_.template read<reg::present>().raw() & bits::ps_card_inserted) != 0;
  }
  // The card detect for sd::detecting_host: 0 without a card, and with one a number that is another
  // after each insertion and removal that poll() saw. Nothing for a slot without the wire.
  std::optional<std::uint32_t> card_sign() const noexcept {
    if (o_.card_detect_broken)
      return std::nullopt;
    return card_present() ? 2 * detects_ + 1 : 0;
  }
  // The level of the slot's lock switch wire (sd::lock_switch_host; 2.2.9, SDWP#). It says
  // nothing on a board without the wire, so sd::card asks only a host in sd::obeys_lock.
  bool write_protected() const noexcept {
    return ready_ && (r_.template read<reg::present>().raw() & bits::ps_write_enabled) == 0;
  }

  // The divided clock nearest below `hz` (3.2.1): a 10-bit divider of base / 2N on version
  // 3 controllers, powers of two up to 256 before; the internal clock is waited for, then
  // the SD clock is enabled.
  io::result<std::uint32_t> set_clock(std::uint32_t hz) noexcept;

  io::result<void> set_bus_width(std::uint8_t width) noexcept;

  // High speed (sd::high_speed_host). A controller whose clock the caller gave is taken to
  // have it, as its capabilities say nothing (the BCM2835's read 0). The timing changes with
  // the SD clock stopped (2.2.11); the next set_clock() starts it.
  bool has_high_speed() const noexcept {
    return o_.base_clock_hz != 0 ||
           (ready_ && (r_.template read<reg::capabilities>().raw() & bits::cap_high_speed) != 0);
  }
  io::result<void> set_high_speed(bool on) noexcept;

  // Queues `r`; it starts at the next poll() (never completes here).
  void submit(sd::request& r) noexcept { q_.push_back(r); }

  // Moves the running request on; starts the next. True if anything happened.
  // Card insertion and removal are acknowledged here whatever runs (a level-triggered
  // line would otherwise stay up), and so is anything pending with no request running.
  bool poll() noexcept;

  // Whether a request runs or waits to.
  [[nodiscard]] bool has_requests() const noexcept { return cur_ != nullptr || !q_.empty(); }
  // Whether the running request waits until the card is done with the one before it, which raises
  // no interrupt: only a poll() finds it.
  [[nodiscard]] bool waits_for_card() const noexcept {
    return cur_ != nullptr && phase_ == phase::inhibit;
  }
  // When poll() is to look though no interrupt came: each busy_period while it waits_for_card().
  static constexpr time::duration busy_period = time::milliseconds(1);
  [[nodiscard]] time::instant next_deadline() const noexcept {
    return waits_for_card() ? clock_.now() + busy_period : time::instant::max();
  }

  // Fails every request with closed and stops the controller's clock. An armed interrupt
  // function is called, so that its waiter finds the host shut down.
  void shutdown() noexcept;

  // --- sdio::host_controller, with an sdio_slot ------------------------------------------
  // Has poll() call `fn` once, when the card holds its interrupt (at once if it does), or
  // when the host is not running. The flag is off again before the call, so a level the
  // card still holds does not keep the interrupt line up.
  void arm_card_interrupt(void (*fn)(void* context) noexcept, void* context) noexcept
    requires takes_sdio;
  void disarm_card_interrupt() noexcept
    requires takes_sdio;

private:
  enum class phase : std::uint8_t { inhibit, command, data, busy };

  bool start_next() noexcept;

  // One step of the running request; false if it waits for the controller.
  bool step() noexcept;

  // Checks the request, waits for the inhibit bits and writes the command.
  bool issue(sd::request& r) noexcept;

  // R2: the controller drops the CRC and stores register bits [127:8] in [119:0] (2.2.7);
  // shifted back to the register's numbering, bits [7:0] zero.
  void read_response(sd::request& r) noexcept;

  io::error map_error(std::uint32_t st) noexcept;

  // Software Reset for the CMD line (and the DAT line): after an error, or to stop a
  // request (3.10). Bounded.
  void line_reset(bool dat) noexcept;
  bool reset(std::uint32_t which) noexcept;

  // Writes a register that may be written again at once; a bcm2835_emmc then waits.
  template <class Reg>
  void write_apart(std::uint32_t value) noexcept {
    r_.template write<Reg>(value);
    if constexpr (writes_apart)
      wait_for_crossing();
  }
  // Never inlined: the wait has nothing to gain from its ten or so copies.
  [[gnu::noinline]] void wait_for_crossing() noexcept
    requires writes_apart;

  // Prepares the request's DMA: the Transfer Mode bit that starts it, or 0 for the data port.
  std::uint32_t start_dma(const sd::request& r) noexcept
    requires takes_dma;
  // The end of the running request's DMA, if it has one, after a reset of the DAT line that
  // finished or did not (adma2.hpp).
  void stop_dma(bool stopped) noexcept
    requires takes_dma;
  // The data phase of a request that DMA moves.
  bool dma_step(sd::request& r, std::uint32_t st) noexcept
    requires takes_dma;

  // Disarms the card interrupt and calls its function; false: none was armed.
  bool call_card_waiter() noexcept
    requires takes_sdio;

  // Completes `running` (or null) and every queued request with closed, and calls the card
  // interrupt's function: true if there was any. The last act of a stop: a program that is
  // told may call init and submit() at once, and those requests are the new start's.
  bool close_all(sd::request* running) noexcept;

  void finish(io::result<void> s) noexcept {
    sd::request* r = std::exchange(cur_, nullptr);
    r->status = s;
    r->on_complete(*r);
  }

  // The clock until init() gives one: never read (nothing runs before init).
  struct no_clock {
    time::instant now() const noexcept { return {}; }
  };
  static inline no_clock no_clock_{};

  mutable regs::block<B> r_{}; // reading Present State changes nothing
  time::clock_ref clock_{no_clock_};
  options o_{};
  std::uint32_t version_ = 0, base_hz_ = 0, clock_hz_ = 0;
  std::uint32_t detects_ = 0; // insertions and removals that poll() saw
  intrusive_list<sd::request> q_;
  sd::request* cur_ = nullptr;
  phase phase_ = phase::inhibit;
  std::uint32_t moved_ = 0;
  time::instant inhibit_since_{};
  host_stats stats_{};
  bool ready_ = false, removed_ = false, waiting_ = false;

  // Who waits for the card's interrupt; no fn: nobody, and its flag is off.
  struct card_waiter {
    void (*fn)(void*) noexcept = nullptr;
    void* context = nullptr;
  };
  struct no_card_waiter {};
  [[no_unique_address]] std::conditional_t<takes_sdio, card_waiter, no_card_waiter> card_waiter_{};
  [[no_unique_address]] typename dma_engine_of<B>::type dma_{};
};

} // namespace vtr::sdhci

#include <vtr/sdhci/detail/sdhci_impl.hpp> // IWYU pragma: export

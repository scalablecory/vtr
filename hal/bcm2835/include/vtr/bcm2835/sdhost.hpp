// The BCM2835's own SD controller, SDHOST (`brcm,bcm2835-sdhost`, 0x7e202000), as an
// sd::host_controller (libraries/storage/sd, decision 0080): the other way to a Raspberry
// Pi's card, for a board that needs the Arasan controller (hal/sdhci) for its Wi-Fi chip.
// Programmed I/O through the FIFO; no DMA.
//
// Broadcom's manual does not describe the block. What is known of it comes from Linux
// (drivers/mmc/host/bcm2835.c, and the Raspberry Pi kernel's bcm2835-sdhost.c, read as
// references and not copied) and from QEMU (hw/sd/bcm2835_sdhost.c). The README's table says
// for each register which of the two says it.
//
// One request runs at a time, moved on by poll():
//  - ready: the block has no command under way (SDCMD.NEW clear), its state machine
//    (SDEDM.FSM) is in ident or data mode, and its FIFO is empty: a word left from an
//    earlier transfer would shift this one. Then the block size and count, the argument and
//    the command are written;
//  - command: NEW clears when the response has come; SDCMD.FAIL or an error bit of SDHSTS
//    ends the request. No interrupt says that NEW cleared;
//  - data: as many words as SDEDM's FIFO level allows, never waiting for more;
//  - settle: every word has moved, and the state machine finishes the last block (its CRC,
//    or the card's programming). Errors are looked at once more after it;
//  - busy: an R1b command's end of busy (SDHSTS.BUSY_IRPT). Not for CMD7, nor for CMD12 after
//    a read: the card is not writing, no source says that the block reports an end of busy
//    that never began, and Linux does not ask for it there either (it sends both as R1).
//
// poll() never waits: it returns true while something is under way that no interrupt announces, so
// that the loop calls it again: a command, the inside of a block, a whole write. It returns false
// when the block's interrupt will (a read's next block of `fifo_threshold` words or more, the end
// of busy). So a write keeps the core awake to its end, and a bound that passes while the block is
// silent is seen at the next call, at the latest at sd::card's own limit.
//
// Lost words. If poll() comes late the 16-word FIFO fills. Neither source says whether the
// block then stops the card's clock or loses words; Linux's driver works as if it stopped.
// The driver relies on neither: a request succeeds only when exactly its bytes have come
// through an empty FIFO, so a loss makes it fail (SDHSTS.FIFO_ERROR, or words that never
// come), and never gives short or shifted data.
//
// Bounds, by the clock init() is given; past one, the request fails and the block is reset:
//  - `command_limit` for NEW, and for the block to be ready: io_failure;
//  - `wait_limit` without a word moving, for the last block to settle, or for busy to end:
//    timed_out, or io_failure when the block is idle with words missing.
// What a bound leaves behind: nothing that touches memory, since the processor moves every
// word. The card may still be sending or programming; sd::card's CMD12 and CMD13 deal with
// that. The reset takes the block's power bit away for `power_settle`. The Raspberry Pi's
// card has a supply of its own; on a board where the bit switches the card's supply, the
// card must be initialized again.
//
// A failed or canceled request leaves the block usable without a reset: the status and the
// block count are cleared, and the next request tells the state machine to go to data mode
// and waits until it has, and until the FIFO is empty.
//
// The block divides the core clock, which the composition gives: see the README for what
// that clock must not do. The card's pins (GPIO 48 to 53, pins.hpp's card_sdhost) are routed
// by the composition, before init().
//
// A host that is not running (before init(), after shutdown()) completes every request it
// is given with closed, from its next poll().
//
// The bodies are in detail/sdhost_impl.hpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <utility>
#include <vtr/bcm2835/error.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/io/error.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/sd/sd.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

namespace sdhost_regs {
inline constexpr std::uint32_t cmd = 0x00, arg = 0x04, tout = 0x08, cdiv = 0x0c, rsp0 = 0x10,
                               rsp1 = 0x14, rsp2 = 0x18, rsp3 = 0x1c, hsts = 0x20, vdd = 0x30,
                               edm = 0x34, hcfg = 0x38, hbct = 0x3c, data = 0x40, hblc = 0x50;
// SDCMD.
inline constexpr std::uint32_t cmd_new = 1u << 15, cmd_fail = 1u << 14, cmd_busywait = 1u << 11,
                               cmd_no_response = 1u << 10, cmd_long_response = 1u << 9,
                               cmd_write = 1u << 7, cmd_read = 1u << 6, cmd_index_mask = 0x3f;
// SDHSTS; every bit clears when written as 1.
inline constexpr std::uint32_t sts_busy = 1u << 10, sts_block = 1u << 9, sts_sdio = 1u << 8,
                               sts_rew_time_out = 1u << 7, sts_cmd_time_out = 1u << 6,
                               sts_crc16 = 1u << 5, sts_crc7 = 1u << 4, sts_fifo = 1u << 3,
                               sts_data = 1u << 0;
inline constexpr std::uint32_t sts_errors =
    sts_rew_time_out | sts_cmd_time_out | sts_crc16 | sts_crc7 | sts_fifo;
inline constexpr std::uint32_t sts_events = sts_busy | sts_block | sts_sdio | sts_data;
// SDEDM.
inline constexpr std::uint32_t edm_fsm_mask = 0xf, edm_level_shift = 4, edm_level_mask = 0x1f,
                               edm_write_threshold_shift = 9, edm_read_threshold_shift = 14,
                               edm_threshold_mask = 0x1f, edm_force_data_mode = 1u << 19;
inline constexpr std::uint32_t fsm_ident = 0, fsm_data = 1, fsm_read_data = 2, fsm_write_data = 3,
                               fsm_read_wait = 4, fsm_read_crc = 5, fsm_write_crc = 6,
                               fsm_write_wait1 = 7, fsm_write_start1 = 0xa;
// SDHCFG.
inline constexpr std::uint32_t cfg_busy_irq = 1u << 10, cfg_data_irq = 1u << 4,
                               cfg_slow_card = 1u << 3, cfg_wide_ext = 1u << 2,
                               cfg_wide_int = 1u << 1;
inline constexpr std::uint32_t fifo_words = 16, max_divisor = 0x7ff, max_blocks = 0x1ff,
                               max_block_size = 1024;
// The FIFO thresholds Linux sets, for a fault of the block that its driver names only as
// "silicon bug"; and the data timeout before a clock is set, in card clocks.
inline constexpr std::uint32_t fifo_threshold = 4, reset_timeout_clocks = 0xf0'0000;
} // namespace sdhost_regs

// SDCDIV for a card clock of at most `hz` from `core_hz`: the clock is core / (value + 2).
// Nothing when even the largest divisor leaves it faster.
constexpr std::optional<std::uint32_t> sdhost_divider(std::uint32_t core_hz,
                                                      std::uint32_t hz) noexcept {
  if (hz == 0)
    return std::nullopt;
  const std::uint64_t ratio = (std::uint64_t{core_hz} + hz - 1) / hz;
  const std::uint64_t value = ratio < 2 ? 0 : ratio - 2;
  if (value > sdhost_regs::max_divisor)
    return std::nullopt;
  return static_cast<std::uint32_t>(value);
}

inline constexpr std::uint32_t sdhost_identification_hz = 400'000; // the card's clock at first

// What the composition says of the board.
struct sdhost_config {
  std::uint32_t core_hz = 0; // required: the core clock that feeds the block

  // Refuses a clock that was not given, and one that no divisor brings down to
  // sdhost_identification_hz.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return core_hz != 0 && sdhost_divider(core_hz, sdhost_identification_hz).has_value();
  }
};

// What a composition can watch a card and its controller by; counted since construction.
struct sdhost_stats {
  std::uint64_t commands = 0, data_blocks = 0;
  std::uint64_t command_timeouts = 0, command_errors = 0; // no response; CRC7 or FAIL alone
  std::uint64_t data_timeouts = 0, data_errors = 0;       // REW_TIME_OUT; CRC16
  std::uint64_t fifo_errors = 0;  // FIFO_ERROR, or the block idle with words missing or left
  std::uint64_t limits = 0;       // requests ended by one of the bounds above
  std::uint64_t resets = 0;       // of the block, after a bound
  std::uint64_t cancels = 0;      // requests canceled while running
  std::uint64_t stray_events = 0; // an interrupt with no request running
};

// The controller, an sd::host_controller; the header's comment is its contract.
template <regs::bus B>
class sdhost {
public:
  static constexpr time::duration command_limit = time::milliseconds(100);
  static constexpr time::duration wait_limit = time::milliseconds(750);
  static constexpr time::duration power_settle = time::milliseconds(20);

  sdhost() noexcept = default;
  sdhost(const sdhost&) = delete;
  sdhost& operator=(const sdhost&) = delete;
  ~sdhost() { shutdown(); }

  // Resets the block and sets the identification clock and a 1-bit bus. It does not wait:
  // the power bit's two `power_settle` pauses pass in poll(), before the first request
  // starts. `bus`: the block's registers (0x100 bytes); `clock` must outlive the host's use
  // of it. Throws: `invalid_argument` (`bad_config`) for a core clock of 0, or one so fast
  // that no divisor gives the identification clock; then the host is not running. Whether
  // the block is there cannot be asked: it has no version register.
  void init(B bus, time::clock_ref clock, const sdhost_config& config);

  [[nodiscard]] bool ready() const noexcept { return ready_; }
  [[nodiscard]] const sdhost_stats& stats() const noexcept { return stats_; }

  // --- sd::host_controller -------------------------------------------------------------
  // The block has no card detect: true while the host runs. A command to a slot without a
  // card ends as timed_out where the block reports it. The Raspberry Pi kernel's driver
  // (bcm2835-sdhost.c) says that it "doesn't report any errors for a disconnected
  // interface": then the response is 0, and sd::card fails the request by the card state in
  // it.
  bool card_present() const noexcept { return ready_; }
  // The fastest clock of at most `hz`; the block's data timeout follows it (500 ms).
  // invalid_argument when the host does not run or no divisor is large enough.
  io::result<std::uint32_t> set_clock(std::uint32_t hz) noexcept;
  io::result<void> set_bus_width(std::uint8_t width) noexcept;
  // Queues it; it starts at a later poll() (never completes here).
  void submit(sd::request& request) noexcept { q_.push_back(request); }
  // Moves the running request on and starts the next. True: call again before sleeping.
  bool poll() noexcept;
  // Fails every request with closed and turns the block off.
  void shutdown() noexcept;

private:
  enum class power_state : std::uint8_t { on, off, rising };
  enum class phase : std::uint8_t { ready, command, data, settle, busy };
  // What a step did: moved the request on; is waiting for something no interrupt
  // announces; is waiting for the interrupt.
  enum class progress : std::uint8_t { moved, look_again, wait };

  std::uint32_t read(std::uint32_t offset) noexcept {
    return bus_.template read<std::uint32_t>(offset);
  }
  void write(std::uint32_t offset, std::uint32_t value) noexcept {
    bus_.template write<std::uint32_t>(offset, value);
  }

  void begin_reset() noexcept;
  void advance_power() noexcept;
  bool start_next() noexcept;
  progress step() noexcept;
  progress make_ready(sd::request& r) noexcept;
  // Whether the block is told to wait for the card's busy after `c` (the header comment).
  bool expects_busy(const sd::command& c) const noexcept;
  void issue(sd::request& r) noexcept;
  progress step_command(sd::request& r) noexcept;
  progress step_data(sd::request& r) noexcept;
  progress step_settle(sd::request& r) noexcept;
  progress step_busy() noexcept;

  void enter(phase next) noexcept {
    phase_ = next;
    since_ = clock_.now();
  }
  bool past(time::duration limit) const noexcept { return clock_.now() - since_ >= limit; }
  // Empties the FIFO of what it holds now; true if it was empty.
  bool drained(std::uint32_t edm) noexcept;
  // The transfer interrupts of the running request, none when it ends.
  void set_interrupts(std::uint32_t which) noexcept { write(sdhost_regs::hcfg, config_ | which); }
  io::error map_error(std::uint32_t bad) noexcept; // SDHSTS's error bits; counts one
  // Ends the request after an error the block reported, the block left usable.
  progress fail(io::error e) noexcept;
  // Ends it at a bound: the block is reset.
  progress fail_at_limit(io::error e) noexcept;
  void finish(io::result<void> status) noexcept;
  // Completes `running` (or null) and every queued request with closed; true if there was
  // one. The last act of a stop: a program that is told may call init and submit() at once,
  // and those requests are the new start's.
  bool close_all(sd::request* running) noexcept;

  // The clock until init() gives one: never read (nothing runs before init).
  struct no_clock {
    time::instant now() const noexcept { return {}; }
  };
  static inline no_clock no_clock_{};

  B bus_{};
  time::clock_ref clock_{no_clock_};
  std::uint32_t core_hz_ = 0;
  // What SDHCFG, SDCDIV and SDTOUT are to hold: written again after a reset (and QEMU
  // does not let them be read).
  std::uint32_t config_ = 0, divider_ = 0, timeout_clocks_ = sdhost_regs::reset_timeout_clocks;
  intrusive_list<sd::request> q_;
  sd::request* cur_ = nullptr; // the running request, null when none
  phase phase_ = phase::ready; // of cur_
  power_state power_ = power_state::on;
  bool ready_ = false;          // between init() and shutdown()
  bool wrote_ = false;          // the last command with data was a write
  std::uint32_t words_ = 0;     // of cur_'s data, moved through the FIFO
  time::instant since_{};       // when cur_'s phase began, or its last word moved
  time::instant power_since_{}; // when power_ changed
  sdhost_stats stats_{};
};

} // namespace vtr::bcm2835

#include <vtr/bcm2835/detail/sdhost_impl.hpp> // IWYU pragma: export

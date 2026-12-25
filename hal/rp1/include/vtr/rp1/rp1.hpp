// The RP1 endpoint layer: what a driver of an RP1 block (GPIO, SPI, I²C, PWM, I²S, ADC, DMA,
// the USB hosts, the GEM) takes from the chip. RP1 is one PCIe function (RP1 Peripherals,
// chapter 6) whose BAR1 holds every peripheral block and BAR2 the 64 KiB shared SRAM
// (2.3.1); its 61 level and edge interrupt sources each drive one MSI-X vector, configured
// through PCIE_CFG's MSIX_CFG registers (6.1, Tables 86 and 89; 6.2).
//
// Bring-up, in order:
//  1. identify(dev): the function is an RP1 (vendor, device, revision), its firmware has run
//     (BAR1 above 64 KiB), and its MSI-X capability is read (a table that does not fit its
//     BAR leaves the chip without interrupts: polled).
//  2. map_bars(info, bridge, map): BAR1, BAR2 and the MSI-X table's BAR are mapped through
//     the host bridge's windows (decision 0039). A test gives the model's windows instead.
//  3. chip::start(dev, info, windows): CHIP_ID is C0, memory decoding and bus mastering on,
//     every MSIX_CFG and table entry masked, MSI-X enabled.
//  4. chip::claim(block) hands a block out once, as a move-only `peripheral`: its register
//     window (and 2.4's atomic aliases where it has them), its RP1 system address for DMA,
//     its clock's rate and its interrupt sources. Destroying the peripheral masks its
//     vectors and frees the block.
//  5. peripheral::route(k, lines, line) points source k's vector at a platform interrupt
//     line (machine::interrupt_lines: GICv2m on virt, the BCM2712 MIP on a Pi 5). A level
//     source runs with IACK_EN: its vector masks itself when it fires and the sub-driver's
//     acknowledge(k), after its poll() has drained the block, unmasks it; if the source is
//     still high then RP1 sends a new MSI (6.2), so an event during the handler is not lost.
//     An unrouted source costs no vector; pending(k) polls it.
//
// Ordering (decision 0095): host writes are posted. A spurious MSI (an IACK overtaking the
// block's own clear inside RP1) is harmless: the sub-driver finds nothing to do. A link that
// drops reads all ones: CHIP_ID and INTSTATH (whose top bits have no source) read as all
// ones are "device gone", never data.
//
// Whole-chip reset is the root port's secondary bus reset (pci::secondary_reset): stop()
// first, then reset, then firmware_wait for RP1's firmware to size BAR1 again, then
// assignment and bring-up as above. RP1's RESETS block (0x4001_4000) has no public register
// description and is not driven; each block's own reset is its driver's.
//
// Context: the chip and its peripherals are used from one core; route, acknowledge and
// pending are not interrupt-safe (the platform's handler only raises its line).
#pragma once

#include <array>
#include <concepts>
#include <cstdint>
#include <expected>
#include <optional>
#include <type_traits>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp1/blocks.hpp>

namespace vtr::rp1 {

// Failures, classified by decision 0096 item 4. Item 2 (an outcome the caller's control flow
// handles): not_rp1 (a probe of another function), no_msi and no_vector (routing refused:
// the caller polls instead). Item 6 (the operation could not do what it promised): every
// other value.
enum class error : std::uint8_t {
  not_rp1,              // the function is not an RP1 (vendor or device ID)
  unsupported,          // an RP1 of another revision, or a B0 CHIP_ID
  firmware_not_running, // BAR1 is 64 KiB or less: RP1's firmware has not resized it
  bar_unassigned,       // a BAR is absent, not memory, misaligned or outside the bridge
  map_failed,           // the platform's mapper refused a BAR
  device_gone,          // a register read all ones: the link is down
  not_started,          // the chip is not started (or was stopped)
  busy,                 // start on a started chip; stop with blocks still claimed
  in_use,               // the block is already claimed
  invalid_argument,     // a source index past the block's sources
  no_msi,               // no usable MSI-X table, or the platform gives no message
  no_vector,            // the vector is past the table, or the line past the platform's
  timeout,              // a bounded wait expired
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::not_rp1:
    return "this device is not the Raspberry Pi 5's I/O chip";
  case error::unsupported:
    return "the I/O chip is a revision that this program does not know";
  case error::firmware_not_running:
    return "the I/O chip's own firmware is not running: did the board's firmware reset it?";
  case error::bar_unassigned:
    return "the I/O chip has no address in memory";
  case error::map_failed:
    return "the I/O chip's memory could not be mapped";
  case error::device_gone:
    return "the I/O chip does not answer any more: its link is down";
  case error::not_started:
    return "the I/O chip is not started";
  case error::busy:
    return "the I/O chip is started already, or a part of it is still in use";
  case error::in_use:
    return "something else uses this part of the I/O chip";
  case error::invalid_argument:
    return "this part of the I/O chip has no such interrupt";
  case error::no_msi:
    return "the I/O chip cannot send interrupts here: ask it instead of waiting";
  case error::no_vector:
    return "there is no such interrupt line: ask the I/O chip instead of waiting";
  case error::timeout:
    return "the I/O chip did not answer in time";
  }
  return "unknown error";
}
template <class T>
using result = std::expected<T, error>;

// How the endpoint reaches a BAR: a regs::bus whose offsets are bytes from where it starts,
// and `at(off)`, the same kind of window starting `off` bytes further on.
template <class W>
concept window = regs::bus<W> && std::copyable<W> && requires(const W& w, std::uint32_t off) {
  { w.at(off) } -> std::same_as<W>;
};

// A mapped BAR, through volatile accesses (regs::mmio_bus). Device-nGnRE (or the x86 UC
// mapping) orders register accesses; `Barriers` is regs::mmio_bus's policy.
template <class Barriers = regs::no_barriers>
class mmio_window {
public:
  constexpr mmio_window() noexcept = default;
  explicit mmio_window(volatile void* base) noexcept
      : base_(static_cast<volatile std::byte*>(base)) {}
  template <regs::word T>
  T read(std::uint32_t off) noexcept {
    return regs::mmio_bus<Barriers>(base_ + off).template read<T>(0);
  }
  template <regs::word T>
  void write(std::uint32_t off, T value) noexcept {
    regs::mmio_bus<Barriers>(base_ + off).template write<T>(0, value);
  }
  [[nodiscard]] mmio_window at(std::uint32_t off) const noexcept {
    return mmio_window(base_ + off);
  }
  [[nodiscard]] volatile void* base() const noexcept { return base_; }

private:
  volatile std::byte* base_ = nullptr;
};
static_assert(window<mmio_window<>>);

// PCIE_CFG's registers the host uses (6.1, Tables 86, 89 to 91), from the pcie block's base.
namespace pcie_cfg {
inline constexpr std::uint32_t msix_cfg0 = 0x008, intstat_low = 0x108, intstat_high = 0x10c;
inline constexpr unsigned msix_cfg_count = 64;
// MSIX_CFG_n: ENABLE, TEST (ORed with the source), IACK (self-clearing: unmask), IACK_EN.
inline constexpr std::uint32_t enable = 1u << 0, test = 1u << 1, iack = 1u << 2, iack_en = 1u << 3;
[[nodiscard]] constexpr std::uint32_t msix_cfg(unsigned vector) noexcept {
  return msix_cfg0 + 4 * vector;
}
} // namespace pcie_cfg
// SYSINFO (BAR1 + 0): CHIP_ID, PLATFORM (bit 1 ASIC, bit 0 FPGA).
namespace sysinfo {
struct chip_id : regs::reg<0x0, std::uint32_t, regs::access::ro> {};
struct platform : regs::reg<0x4, std::uint32_t, regs::access::ro> {};
} // namespace sysinfo

// What identify() read from configuration space.
struct function_info {
  std::array<pci::bar, 3> bars{}; // BAR0 to BAR2
  pci::msix_info msix{};
  bool msix_usable = false; // a capability whose table fits a memory BAR
};

// The windows the chip runs over: BAR1 (the blocks), BAR2 (the SRAM) and the MSI-X table
// (none: `msix_entries` 0).
template <window W>
struct bar_windows {
  W peripherals{};
  W sram{};
  W msix_table{};
  std::uint64_t peripheral_bytes = 0; // BAR1's size: a block past it cannot be claimed
  std::uint16_t msix_entries = 0;
};

// Checks that `dev` is an RP1 whose firmware has run, and reads its BARs and MSI-X
// capability. BARs are sized with decoding off (pci::device::read_bar).
template <pci::config_access C>
result<function_info> identify(pci::device<C>& dev) noexcept;

// Maps BAR1, BAR2 and the MSI-X table through `bridge` with `map` (machine::mmio_mapper).
// bar_unassigned for a BAR that is absent, not memory, not aligned to its size or outside
// every window; map_failed when the mapper refuses. A table the mapper or bridge refuses
// leaves msix_entries 0 (polled), as an unusable capability does.
template <class Barriers = regs::no_barriers, class Map>
  requires machine::mmio_mapper<std::remove_cvref_t<Map>>
result<bar_windows<mmio_window<Barriers>>>
map_bars(const function_info& found, const pci::host_bridge& bridge, Map&& map) noexcept;

// The rates the chip reports for its clocks, copied at start; the composition corrects one
// with chip::set_clock_hz after reprogramming a generator (clocks.hpp).
struct chip_config {
  std::array<std::uint32_t, clock_count> clock_hz = default_clock_hz;
  // Refuses a table without the crystal's or clk_sys's rate (every block's clock derives
  // from them); a rate of 0 elsewhere means unknown.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return clock_hz[static_cast<unsigned>(clock_id::xosc)] != 0 &&
           clock_hz[static_cast<unsigned>(clock_id::sys)] != 0;
  }
};

// Which of 2.4's write aliases a window writes through.
enum class alias : std::uint8_t { xor_bits = 1, set_bits = 2, clear_bits = 3 };

template <window W>
class chip;

// One claimed block (see the header comment): move-only; its destructor masks its routed
// vectors and frees the block. It points at its chip, which must outlive it.
template <window W>
class peripheral {
public:
  peripheral(peripheral&& other) noexcept : chip_(other.chip_), id_(other.id_) {
    other.chip_ = nullptr;
  }
  peripheral& operator=(peripheral&& other) noexcept;
  peripheral(const peripheral&) = delete;
  peripheral& operator=(const peripheral&) = delete;
  ~peripheral();

  [[nodiscard]] block_id id() const noexcept { return id_; }
  // The block's registers (its normal view: reads and writes as Table 2's block defines).
  [[nodiscard]] W registers() const noexcept;
  // 2.4's write alias `kind` (a read of xor_bits peeks a FIFO without popping it); nothing
  // for a block without atomic access.
  [[nodiscard]] std::optional<W> atomic(alias kind) const noexcept;
  // The block's base in RP1's 40-bit system map (a DMA channel's peripheral address).
  [[nodiscard]] std::uint64_t system_address() const noexcept { return rp1::system_address(id_); }
  // The rate of the clock that times the block's interface; 0 when none is known.
  [[nodiscard]] std::uint32_t clock_hz() const noexcept;
  [[nodiscard]] unsigned sources() const noexcept { return info(id_).sources; }

  // Points the block's source `nth` (0 to sources() - 1) MSI-X vector at platform line
  // `line` (`lines`: a machine::interrupt_lines) and enables it, with IACK_EN for a level
  // source. invalid_argument past sources(); no_msi without a usable table, or when the
  // platform's message is empty; no_vector for a vector past the table or a line past
  // lines.lines(). Routing a routed source again moves it.
  template <class Lines>
  result<void> route(unsigned nth, const Lines& lines, unsigned line) noexcept;
  // Masks source `nth`'s vector (nothing if it is not routed).
  void unroute(unsigned nth) noexcept;
  // The line source `nth` is routed to, if it is.
  [[nodiscard]] std::optional<unsigned> line(unsigned nth) const noexcept;
  // After the block's poll() has handled what it found: unmasks a level source's vector
  // (IACK), so a source still high sends a new MSI. Nothing for an edge or unrouted source.
  void acknowledge(unsigned nth) noexcept;
  // Whether source `nth` is high now (INTSTAT, raw). invalid_argument past sources().
  [[nodiscard]] result<bool> pending(unsigned nth) noexcept;

private:
  friend class chip<W>;
  peripheral(chip<W>* owner, block_id id) noexcept : chip_(owner), id_(id) {}
  chip<W>* chip_;
  block_id id_;
};

// The endpoint: the BARs, the claims and the MSI-X vectors. Neither copied nor moved
// (peripherals point at it).
template <window W>
class chip {
public:
  chip() noexcept = default;
  chip(const chip&) = delete;
  chip& operator=(const chip&) = delete;

  // Step 3 of the header comment. invalid_argument for a config valid() refuses (before
  // any access); device_gone when CHIP_ID reads all ones; unsupported for any CHIP_ID but
  // C0's; busy when already started. Nothing is claimed after it.
  template <pci::config_access C>
  result<void> start(pci::device<C>& dev, const function_info& found, const bar_windows<W>& windows,
                     const chip_config& config = {}) noexcept;
  // Before a reset or shutdown: busy while any block is claimed; otherwise every vector is
  // masked and MSI-X disabled, and the chip is stopped.
  template <pci::config_access C>
  result<void> stop(pci::device<C>& dev) noexcept;
  [[nodiscard]] bool started() const noexcept { return started_; }

  // Step 4. not_started; in_use when claimed; bar_unassigned when BAR1 does not reach it.
  result<peripheral<W>> claim(block_id block) noexcept;
  [[nodiscard]] bool claimed(block_id block) const noexcept;

  // Every source's raw level (INTSTATL and INTSTATH), for a handler of a shared line.
  [[nodiscard]] result<std::uint64_t> pending_sources() noexcept;
  [[nodiscard]] std::uint32_t clock_hz(clock_id clock) const noexcept;
  void set_clock_hz(clock_id clock, std::uint32_t hz) noexcept;
  // The MSI-X table's entries, as started (0: no interrupts; every source is polled).
  [[nodiscard]] std::uint16_t msix_entries() const noexcept { return w_.msix_entries; }

private:
  friend class peripheral<W>;
  [[nodiscard]] W pcie() const noexcept { return w_.peripherals.at(info(block_id::pcie).offset); }
  // MSIX_CFG_v off and table entry v masked; the source unrouted.
  void mask_vector(unsigned v) noexcept;
  void release(block_id b) noexcept;

  bar_windows<W> w_{}; // set by start
  pci::msix_info msix_{};
  chip_config config_{};
  std::array<std::uint32_t, (block_count + 31) / 32> claims_{}; // bit per block_id
  std::array<std::uint8_t, source_count> line_{};               // routed line + 1; 0: none
  bool started_ = false;
};

// After a whole-chip reset: waits, bounded, for RP1's firmware to size BAR1 above 64 KiB
// again (it is 64 KiB while the firmware has not run). A stepper as pci::secondary_reset
// is: `poll(now_us)` returns when to call again, or nothing once finished. A function that
// answers with other IDs ends it as not_rp1; the bound ends it as device_gone if the
// function still reads all ones (or retries), else as timeout. BAR1 is sized at every poll:
// call it before assignment, which programs the BARs again.
template <pci::config_access C>
class firmware_wait {
public:
  // The wait's bound and how often BAR1 is sized within it.
  struct timing {
    std::uint32_t bound_us = 1'000'000; // how long the firmware has to come up
    std::uint32_t poll_us = 1'000;
  };
  firmware_wait(pci::device<C> dev, std::uint64_t now_us, timing limits) noexcept
      : dev_(dev), t_(limits), start_(now_us) {}
  firmware_wait(pci::device<C> dev, std::uint64_t now_us) noexcept
      : firmware_wait(dev, now_us, timing{}) {}
  std::optional<std::uint64_t> poll(std::uint64_t now_us) noexcept;
  // Empty while waiting; then the result.
  [[nodiscard]] std::optional<result<void>> outcome() const noexcept { return outcome_; }

private:
  pci::device<C> dev_;
  timing t_;
  std::uint64_t start_;
  std::optional<result<void>> outcome_;
};

// The blocking form, for boot: `now()` returns microseconds of a monotonic clock and
// `sleep(us)` waits about that long. A cooperative caller at run time drives firmware_wait
// from its timer instead.
template <pci::config_access C, class Now, class Sleep>
result<void> wait_for_firmware(pci::device<C> dev, Now&& now, Sleep&& sleep,
                               typename firmware_wait<C>::timing limits = {}) noexcept {
  firmware_wait<C> w(dev, now(), limits);
  while (const auto next = w.poll(now())) {
    const std::uint64_t n = now();
    sleep(*next > n ? *next - n : std::uint64_t{0});
  }
  return *w.outcome();
}

} // namespace vtr::rp1

#include <vtr/rp1/detail/chip.hpp>

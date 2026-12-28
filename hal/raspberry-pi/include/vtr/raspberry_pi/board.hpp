// For a program with a loop of its own, and for who writes a part or a start-up; others hold a
// pi::computer (computer.hpp), which has one of these inside. What belongs to a whole Raspberry Pi,
// for the parts that start with one call (decision 0246):
//
//   namespace pi = vtr::raspberry_pi;
//   static pi::board<aarch64::noncoherent_memory> board(pi::pi3, time);
//   static pi::usb_port usb(board);               // usb_port.hpp
//   static pi::card_slot slot(board);             // card_slot.hpp
//
// It knows where the chip's registers are and how its devices see the memory, and has the one
// connection to the firmware. A program has one board: a second one could take a late answer of the
// firmware for its own. It allocates nothing, and is as static as the parts: devices reach into
// them.
//
// Before it, the program's start-up maps the registers (`model::registers`, 16 MiB) as device
// memory, turns the caches on, and binds the interrupts that the program uses: usb_interrupt,
// card_interrupt and serial_interrupt. `Memory` is the processor's: how one of its pointers becomes
// a physical address, and how its caches are cleaned.
//
// The first start of a part asks the firmware which board this is, and refuses one with another
// chip, whose devices are elsewhere. All questions to the firmware hold the core until it answers,
// within about a millisecond, or for a second when it does not.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/bcm2835/revision.hpp>
#include <vtr/core/address.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::raspberry_pi {

// Boards whose chip has its registers and its memory in the same places.
struct model {
  std::uintptr_t registers = 0;     // the first one's address
  std::uint64_t ram_on_the_bus = 0; // where a device finds the memory's address 0
  std::uint64_t ram_reach = 0;      // how many bytes from there on it reaches
  bcm2835::soc chip = bcm2835::soc::unknown;
};
// The Raspberry Pi 3 (A+, B, B+), the Zero 2 W, the Compute Module 3, and the 2B from version 1.2
// on, which has the 3's chip.
inline constexpr model pi3{.registers = 0x3f00'0000,
                           .ram_on_the_bus = 0xc000'0000,
                           .ram_reach = 0x4000'0000,
                           .chip = bcm2835::soc::bcm2837};

// An interrupt of the chip, as a devicetree writes it for this chip's controller: bank 1 or 2, and
// its number there. bcm2835::line() makes one number of the two.
struct interrupt {
  std::uint8_t bank = 0, number = 0;
  friend bool operator==(interrupt, interrupt) = default;
};
inline constexpr interrupt usb_interrupt{1, 9}, card_interrupt{2, 30}, serial_interrupt{2, 25};

// Where the blocks are behind the first register.
namespace block {
inline constexpr std::uint32_t mailbox = 0xb880, power = 0x10'0000, pins = 0x20'0000,
                               serial = 0x20'1000, card = 0x30'0000, usb = 0x98'0000;
}

// The firmware's error (bcm2835::firmware_error) as the code of a failure.
enum class firmware_failure : std::uint16_t {};
constexpr firmware_failure as_failure(bcm2835::firmware_error why) noexcept {
  return static_cast<firmware_failure>(static_cast<unsigned>(why.what) << 8 | why.code);
}
constexpr bcm2835::firmware_error as_error(firmware_failure why) noexcept {
  const auto word = static_cast<std::uint16_t>(why);
  return {static_cast<bcm2835::firmware_error::kind>(word >> 8), static_cast<std::uint8_t>(word)};
}
// timed_out for one that does not answer, unsupported for one that cannot do it, io_failure for an
// answer that makes no sense.
constexpr vtr::errc to_errc(firmware_failure code) noexcept {
  const bcm2835::firmware_error why = as_error(code);
  switch (why.what) {
  case bcm2835::firmware_error::kind::mailbox:
    return why.code == static_cast<std::uint8_t>(bcm2835::mailbox_error::misaligned)
               ? vtr::errc::unsupported
               : vtr::errc::timed_out;
  case bcm2835::firmware_error::kind::property:
    return why.code == static_cast<std::uint8_t>(bcm2835::property_error::tag_unanswered)
               ? vtr::errc::unsupported
               : vtr::errc::io_failure;
  case bcm2835::firmware_error::kind::refused:
    return why.code == static_cast<std::uint8_t>(bcm2835::firmware_refusal::bad_answer)
               ? vtr::errc::io_failure
               : vtr::errc::unsupported;
  }
  return vtr::errc::io_failure;
}
inline constexpr vtr::error_domain firmware_failure_domain{
    "raspberry-pi firmware", [](std::uint16_t why) noexcept {
      return bcm2835::describe(as_error(static_cast<firmware_failure>(why)));
    }};
constexpr const vtr::error_domain& domain_of(firmware_failure) noexcept {
  return firmware_failure_domain;
}

// The board is not one that the program was made for: which it is, as its bcm2835::board_type.
enum class other_board : std::uint8_t {};
// That in words, with the board's name.
[[nodiscard]] const char* describe(other_board which) noexcept;
constexpr vtr::errc to_errc(other_board) noexcept { return vtr::errc::unsupported; }
inline constexpr vtr::error_domain other_board_domain{
    "raspberry-pi",
    [](std::uint16_t which) noexcept { return describe(static_cast<other_board>(which)); }};
constexpr const vtr::error_domain& domain_of(other_board) noexcept { return other_board_domain; }

// How often a part looks at its device while something runs, though no interrupt came: a line that
// never fires makes answers late by as much, and does not lose them.
inline constexpr time::duration look_period = time::milliseconds(100);

// The chip behind mapped registers: what a board on a real Pi is made of. A simulated one has
// another in its place (testing/sim_pi.hpp).
template <machine::dma_memory Memory>
class mapped_chip {
public:
  using registers = regs::mmio_bus<>;
  using dma_type = machine::linear_dma_domain<Memory>;

  explicit mapped_chip(const model& of) noexcept
      : first_(of.registers), dma_({phys_addr{0}, dma_addr{of.ram_on_the_bus}, of.ram_reach}) {}

  // The registers from `offset` on.
  [[nodiscard]] registers at(std::uint32_t offset) const noexcept {
    return registers(first_ + offset);
  }
  // The memory as the chip's devices see it.
  [[nodiscard]] dma_type& dma() noexcept { return dma_; }

private:
  std::uintptr_t first_;
  dma_type dma_;
};

// The board (above). It outlives its parts, and does not move.
template <machine::dma_memory Memory, class Chip = mapped_chip<Memory>>
class board {
  // The program's clock, a tenth of a microsecond later at each reading: so a wait also ends where
  // the clock stands still, on the bench. A look at a register takes about as long.
  class moving_clock {
  public:
    explicit moving_clock(time::clock_ref clock) noexcept : clock_(clock) {}
    time::instant now() noexcept { return clock_.now() + (looked_ += time::nanoseconds(100)); }

  private:
    time::clock_ref clock_;
    time::duration looked_{};
  };

public:
  using registers = typename Chip::registers;
  using dma_type = typename Chip::dma_type;
  using firmware_type = bcm2835::firmware<registers, Memory, moving_clock>;

  // `time` is the program's executor, or another clock. Asks nothing yet.
  template <time::clock T>
  board(const model& of, T& time) noexcept : board(of, time, Chip(of)) {}
  template <time::clock T>
  board(const model& of, T& time, Chip chip) noexcept
      : model_(of), clock_(time), chip_(std::move(chip)),
        firmware_(chip_.at(block::mailbox), words_, of.ram_on_the_bus, moving_clock(clock_)) {}
  board(const board&) = delete;
  board& operator=(const board&) = delete;

  // Which board this is, by its firmware, which is asked until it has answered once. The parts'
  // start() calls it.
  // Throws: `invalid_argument` (unsupported) for a board with another chip, and for a firmware that
  // does not know the question; `io_failure` with timed_out (the firmware does not answer) or
  // io_failure (its answer is damaged).
  const bcm2835::board_revision& check();

  // The connection to the firmware, for what the program itself asks: the temperature, the network
  // address (bcm2835/firmware.hpp). A call holds the core.
  [[nodiscard]] firmware_type& firmware() noexcept { return firmware_; }

  // --- for the parts ---
  [[nodiscard]] registers at(std::uint32_t offset) const noexcept { return chip_.at(offset); }
  [[nodiscard]] dma_type& dma() noexcept { return chip_.dma(); }
  [[nodiscard]] time::clock_ref clock() const noexcept { return clock_; }

private:
  model model_;
  time::clock_ref clock_;
  Chip chip_;
  alignas(machine::dma_line_bytes) std::array<std::uint32_t, 16> words_{}; // the firmware's too
  firmware_type firmware_;
  std::optional<bcm2835::board_revision> revision_{};
};

} // namespace vtr::raspberry_pi

#include <vtr/raspberry_pi/detail/board_impl.hpp> // IWYU pragma: export

// The slot of a Raspberry Pi for its memory card, as one object (decision 0246):
//
//   static pi::card_slot slot(board);
//   slot.start();
//   sd::card card(slot, time);
//   exec::on_line slot_line(interrupts, 0, slot);  // pi::card_interrupt is bound to line 0
//   exec::run(time, work(card), idle, interrupts, slot_line);
//
// It is sdhci's host for the chip's controller at the slot (the "EMMC" block), with the wait that
// this chip needs between two writes: it is in the type, so nobody can leave it out. The slot does
// not say whether a card is in, so it starts without one, and the card's init() finds out.
//
// The start is no coroutine: it holds the core for some microseconds, and while the firmware
// answers two questions (board.hpp). It allocates nothing.
//
// The Zero W's and the 3's radio is on the same controller in some programs. Then the slot cannot
// have it: it has its six pins and the controller from start() on.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/seat.hpp>
#include <vtr/sd/sd.hpp>
#include <vtr/sdhci/sdhci.hpp>
#include <vtr/time/time.hpp>

namespace vtr::raspberry_pi {

// What `card_slot` says besides sdhci's init_errors.
enum class slot_error : std::uint8_t {
  no_clock, // the firmware says 0 for the controller's clock
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(slot_error) noexcept {
  return "the firmware does not say how fast the clock of the card slot is";
}
constexpr vtr::errc to_errc(slot_error) noexcept { return vtr::errc::unsupported; }
inline constexpr vtr::error_domain slot_error_domain{
    "raspberry-pi card slot",
    [](std::uint16_t why) noexcept { return describe(static_cast<slot_error>(why)); }};
constexpr const vtr::error_domain& domain_of(slot_error) noexcept { return slot_error_domain; }

// The slot (above), an sd::high_speed_host. `Board` is a pi::board, which outlives it. All of it
// runs on one core.
template <class Board>
class card_slot : private sdhci::host<sdhci::bcm2835_emmc<typename Board::registers>> {
public:
  using host_type = sdhci::host<sdhci::bcm2835_emmc<typename Board::registers>>;

  explicit card_slot(Board& board) noexcept : board_(&board) {}

  // Gives the slot its pins and starts its controller, whole or not at all. One that runs is shut
  // down first, and the card in it is to be met anew.
  // Throws: as board::check(); `invalid_argument` (unsupported) without a clock, for a controller
  // that cannot supply 3.3 V, and where a pi::computer's start-up cannot bind the slot's
  // interrupt; `io_failure` (timed_out) for one that does not come out
  // of its reset.
  void start();

  // Every request ends with closed, and the card's clock stops. So does the destructor.
  void shutdown() noexcept {
    host_type::shutdown();
    detail::stand_up(seat_);
  }

  // Whether it was started and has not been shut down.
  using host_type::ready;
  // The driver's counts, and what else it knows of the controller.
  [[nodiscard]] const host_type& facts() const noexcept { return *this; }

  // --- an sd::high_speed_host: as host's ---
  using host_type::card_present; // always, once it is started
  using host_type::has_high_speed;
  using host_type::set_bus_width;
  using host_type::set_clock;
  using host_type::set_high_speed;
  using host_type::submit;

  // --- an event source, for exec::on_line or exec::run ---
  using host_type::poll;
  // When poll() is to look at the latest though no interrupt came; instant::max() when nothing
  // runs. A card that is still busy with the last request is looked at each busy_period: that it is
  // done interrupts nobody.
  [[nodiscard]] time::instant next_deadline() noexcept;

  static constexpr time::duration busy_period = time::milliseconds(1);

private:
  Board* board_;
  [[no_unique_address]] seat_of<Board> seat_{}; // in the loop of a pi::computer
};

} // namespace vtr::raspberry_pi

#include <vtr/raspberry_pi/detail/card_slot_impl.hpp> // IWYU pragma: export

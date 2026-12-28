// For those who write a part of a Raspberry Pi, such as its USB port: how the part gets its
// interrupt and its turn in the loop from a pi::computer, and costs nothing with a pi::board.
//
//   [[no_unique_address]] seat_of<Board> seat_;              // in the part
//   detail::take_seat(*board_, seat_, *this, usb_interrupt); // at the end of start()
//   detail::stand_up(seat_);                                 // in shutdown()
//
// A part has poll() and may have next_deadline(), as exec::on_line asks of a device.
#pragma once

#include <cstdint>
#include <type_traits>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/time/time.hpp>

namespace vtr::raspberry_pi {

// A part's place in the loop of a pi::computer, which alone looks into it. It leaves the loop with
// the part.
class seat : public auto_unlink_hook {
public:
  // Until the next start() the part is not polled, and its interrupt is not served.
  void leave() noexcept {
    if (linked())
      intrusive_list<seat>::erase(*this);
  }

private:
  template <class StartUp>
  friend class computer;
  bool (*poll_)(void*) noexcept = nullptr;
  time::instant (*due_)(void*) noexcept = nullptr;
  void* part_ = nullptr;
  std::uint32_t round_ = 0; // the loop's, in which it was polled last
  std::uint32_t idle_ = 0;  // interrupts in a row that found it with nothing to do
  unsigned line_ = 0;
};

// In the place of one, on a board that has no loop.
struct no_seat {};

namespace detail {
template <class Board>
struct seat_type {
  using type = no_seat;
};
template <class Board>
  requires requires { typename Board::seat_type; }
struct seat_type<Board> {
  using type = typename Board::seat_type;
};
} // namespace detail
// What a part on `Board` holds.
template <class Board>
using seat_of = typename detail::seat_type<Board>::type;

// What a start-up could not do for a computer.
enum class start_up_error : std::uint8_t {
  no_registers, // map_registers gave nothing, or another address
  no_interrupt, // bind said no, or more parts were started than there are lines
  no_screen,    // map_screen gave nothing
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(start_up_error why) noexcept {
  switch (why) {
  case start_up_error::no_registers:
    return "the start-up cannot map the registers of the chip";
  case start_up_error::no_interrupt:
    return "the start-up cannot bind the interrupt of a part";
  case start_up_error::no_screen:
    return "the start-up cannot map the memory of the screen";
  }
  return "unknown error";
}
constexpr vtr::errc to_errc(start_up_error) noexcept { return vtr::errc::unsupported; }
inline constexpr vtr::error_domain start_up_error_domain{
    "raspberry-pi start-up",
    [](std::uint16_t why) noexcept { return describe(static_cast<start_up_error>(why)); }};
constexpr const vtr::error_domain& domain_of(start_up_error) noexcept {
  return start_up_error_domain;
}

namespace detail {
template <class Seat>
void stand_up(Seat& place) noexcept {
  if constexpr (!std::is_same_v<Seat, no_seat>)
    place.leave();
}
// For a part that runs: one whose interrupt cannot be bound is shut down again.
// Throws: `invalid_argument` (unsupported) then.
template <class Board, class Seat, class Part>
void take_seat(Board& board, Seat& place, Part& part, interrupt which) {
  if constexpr (!std::is_same_v<Seat, no_seat>)
    if (!board.take(place, part, which)) {
      part.shutdown();
      vtr::raise<vtr::invalid_argument>(start_up_error::no_interrupt);
    }
}
} // namespace detail

} // namespace vtr::raspberry_pi

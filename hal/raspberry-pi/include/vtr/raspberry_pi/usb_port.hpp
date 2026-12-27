// The USB port of a Raspberry Pi up to the 3, as one object (decision 0246):
//
//   static pi::usb_port usb(board);
//   usb.start();
//   usb::keyboards keys(usb, time, buffers);
//   usb::sockets sockets(usb, time, buffers, keys);
//   exec::on_line usb_line(interrupts, 0, usb);    // pi::usb_interrupt is bound to line 0
//   exec::run(time, work(sockets, keys), idle, interrupts, usb_line);
//
// It is dwc2's host with split transactions, which keyboards and the like need behind a fast hub:
// a 3B's four sockets are on one. On the A+ and the Zeros the one socket is the port itself.
//
// The Ethernet of a 3B is a device on that hub too: pi::network_socket (network_socket.hpp) is a
// taker for usb::sockets, beside those for keyboards and sticks.
//
// The start is no coroutine: it holds the core for some milliseconds, and while the firmware
// answers (board.hpp). It allocates nothing: 35 KB for the transfers are in the object, which so
// is static.
#pragma once

#include <vtr/core/failure.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/dwc2/splits.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/seat.hpp>
#include <vtr/time/time.hpp>

namespace vtr::raspberry_pi {

// The port (above), a usb::host_controller and usb::root_hub. `Board` is a pi::board, which
// outlives it. All of it runs on one core.
template <class Board>
class usb_port
    : private dwc2::host<dwc2::splits<typename Board::registers>, typename Board::dma_type> {
public:
  using host_type = dwc2::host<dwc2::splits<typename Board::registers>, typename Board::dma_type>;

  explicit usb_port(Board& board) noexcept : board_(&board) {}

  // Has the firmware switch the port on, and starts its controller, whole or not at all. One that
  // runs is shut down first: every device on it is to be met anew.
  // Throws: as board::check(); `io_failure` with not_connected (no controller answers: the reason
  // is the firmware's, if that did not switch it on) or timed_out (it does not come out of its
  // reset, or does not become the host); `invalid_argument` (unsupported) for memory that it cannot
  // reach, and where a pi::computer's start-up cannot bind the port's interrupt.
  void start();

  // Every transfer ends with closed, the socket loses its power, and nothing is read or written in
  // memory any more. So does the destructor.
  void shutdown() noexcept {
    host_type::shutdown();
    detail::stand_up(seat_);
  }

  // Whether it was started and has not been shut down.
  using host_type::ready;
  // The driver's counts, and what else it knows of the controller.
  [[nodiscard]] const host_type& facts() const noexcept { return *this; }

  // --- a usb::host_controller and usb::root_hub: as host's ---
  using host_type::port;
  using host_type::set_port_reset;
  using host_type::submit;
  using host_type::translates_transactions;

  // --- an event source, for exec::on_line or exec::run ---
  using host_type::poll;
  // When poll() is to look at the latest though no interrupt came; instant::max() when nothing
  // runs.
  [[nodiscard]] time::instant next_deadline() noexcept;

private:
  Board* board_;
  [[no_unique_address]] seat_of<Board> seat_{}; // in the loop of a pi::computer
};

} // namespace vtr::raspberry_pi

#include <vtr/raspberry_pi/detail/usb_port_impl.hpp> // IWYU pragma: export

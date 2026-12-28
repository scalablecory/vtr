// The serial port of a Raspberry Pi, at pins 8 (it sends) and 10 (it receives) of its header, as
// one object that gives lines (decision 0273):
//
//   static pi::serial_port port(computer, 115'200);
//   port.start();
//   std::array<char, 80> room;
//   for (;;)
//     show(co_await port.read_line(room));
//
// It is serial::port (<vtr/serial/port.hpp>, which says when a line is dropped and how that is
// counted) over the chip's PL011. That one has parity and break detection and holds 32 characters,
// 2.8 ms at 115,200 baud. With a pi::computer its interrupt and its turn in the loop are its own;
// with a pi::board exec::on_line is given pi::serial_interrupt.
//
// A LINE THAT IT GIVES CAN BE THE REST OF ONE when the cable is plugged in while the device sends:
// nothing on the wire tells of that. serial::port's header says what helps.
//
// The pins carry 3.3 V and stand no more: a scale's RS-232 plug needs a level converter.
//
// The PL011 is what a Raspberry Pi 3 has its Bluetooth on. From start() on it is at the header
// instead. A console at the same two pins is the mini UART's, and is silent from then on: vtr's own
// image has its console there, so a program that uses this port shows its messages on the screen.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/arm/pl011_receiver.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/seat.hpp>
#include <vtr/serial/port.hpp>
#include <vtr/time/time.hpp>

namespace vtr::raspberry_pi {

// Why a serial port does not start.
enum class serial_error : std::uint8_t {
  baud_rate, // the UART's clock cannot make it, or the firmware says 0 for the clock
};
// `why` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(serial_error) noexcept {
  return "the clock of the serial port cannot make that baud rate";
}
constexpr vtr::errc to_errc(serial_error) noexcept { return vtr::errc::unsupported; }
inline constexpr vtr::error_domain serial_error_domain{
    "raspberry-pi serial port",
    [](std::uint16_t why) noexcept { return describe(static_cast<serial_error>(why)); }};
constexpr const vtr::error_domain& domain_of(serial_error) noexcept { return serial_error_domain; }

// Whether a board has the program's timers, as a pi::computer does.
template <class Board>
concept has_timers = requires(Board& board) {
  requires io::timer_service<std::remove_reference_t<decltype(board.time())>>;
};

// The port (above). `Board` is a pi::computer or a pi::board, which outlives it.
template <class Board>
class serial_port : private serial::port<arm::pl011::receiver<typename Board::registers>> {
public:
  using port_type = serial::port<arm::pl011::receiver<typename Board::registers>>;

  // Eight data bits, no parity, one stop bit.
  serial_port(Board& board, std::uint32_t baud) noexcept
      : port_type(board.clock(), board.at(block::serial)), board_(&board), baud_(baud) {}
  ~serial_port() { shutdown(); }

  // Gives the port its pins and its baud rate, and listens, by the `rules` for what lies between
  // two characters of a line of this device. One that runs is shut down first.
  // Throws: as board::check(); `invalid_argument` (unsupported) for a baud rate that it cannot
  // have (serial_error), and where a pi::computer's start-up cannot bind its interrupt.
  void start(serial::line_rules rules = {});

  // Listens no more. Who waits for a line is resumed here with closed. Whole lines that have come
  // can still be read.
  void shutdown() noexcept {
    detail::stand_up(seat_);
    port_type::stop();
  }

  using port_type::read_line;
  using port_type::stats;
  // The UART itself.
  using port_type::uart;

  // Sending, as serial::port has it: on a pi::computer without its timers, which it knows; a
  // program with a pi::board names its executor first. It ends once all of it has left pin 8, or
  // throws, and the loop goes on meanwhile.
  //   co_await port.write("Parcel 17\r\n");
  //   const auto weight = co_await port.ask("S\r\n", room, seconds(2)); // a line, or nothing
  using port_type::ask;
  using port_type::write;
  [[nodiscard]] task<void> write(std::string_view text)
    requires has_timers<Board>
  {
    return port_type::write(board_->time(), text);
  }
  [[nodiscard]] task<bool> write(std::string_view text, io::cancel_token stop)
    requires has_timers<Board>
  {
    return port_type::write(board_->time(), text, stop);
  }
  [[nodiscard]] task<std::optional<std::string_view>>
  ask(std::string_view question, std::span<char> room, time::duration patience)
    requires has_timers<Board>
  {
    return port_type::ask(board_->time(), question, room, patience);
  }

  // --- an event source, for exec::on_line or exec::run ---
  using port_type::poll;
  // When poll() is to look at the latest though no interrupt came: each look_period, so a line
  // that never fires costs characters, which is told, and no silence.
  [[nodiscard]] time::instant next_deadline() const noexcept;

private:
  Board* board_;
  std::uint32_t baud_;
  [[no_unique_address]] seat_of<Board> seat_{}; // in the loop of a pi::computer
};

} // namespace vtr::raspberry_pi

#include <vtr/raspberry_pi/detail/serial_port_impl.hpp> // IWYU pragma: export

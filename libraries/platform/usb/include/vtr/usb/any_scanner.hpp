// Barcode scanners, card readers and number pads, as one object that gives lines (decision 0273).
// To a computer all of them are keyboards, which type a number and press Enter:
//
//   static usb::any_scanner scanner(controller, time, buffers);
//   scanner.start();
//   std::array<char, 40> room;
//   for (;;) {
//     const std::string_view number = co_await scanner.read_line(room);
//     ...
//   }
//
// It is every scanner that is plugged in, in any socket, now or later. A line that it gives is
// whole and as it was typed, by one scanner: each has a line of its own until its Enter, so two
// that type at once never mix. A line of which something is missing or uncertain is dropped, up to
// its Enter, and counted in stats(); read_line() goes on waiting for a good one. These are dropped:
//
//   too_long   more than most_characters, or more than read_line() has room for.
//   damaged    a report was lost or in error; a key that types no character that is known here, or
//              one with Control, Alt or the like held (some scanners type a character's number so);
//              two keys in one report, whose order nobody can tell; a scanner that was pulled out,
//              whose half line goes with it; and the first line of one that began to type within
//              `settle` of being plugged in, or of start(): it may be the rest of a number.
//   no_room    `room` characters of lines were waiting already, and nobody read them.
//
// Backspace takes a character back. An Enter with nothing before it is nothing. The characters are
// those of a US layout, and a number pad's.
//
// Lines that were typed before read_line() is called wait for it, the oldest first. A program that
// wants only what is typed from now on calls forget().
//
// For single keys there is usb::any_keyboard, and for sticks or a network beside it usb::sockets.
//
// Memory: as any_keyboard.hpp says; the line of each scanner is in its task's frame.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/detail/typed_alone.hpp>
#include <vtr/usb/hid_keyboard.hpp>
#include <vtr/usb/keyboards.hpp>
#include <vtr/usb/socket.hpp>
#include <vtr/usb/sockets.hpp>

namespace vtr::usb {

// What `any_scanner` counts: lines, and by why it dropped them (above).
struct scanner_stats {
  std::uint64_t lines = 0; // that were whole and good, and had room to wait
  std::uint64_t too_long = 0;
  std::uint64_t damaged = 0;
  std::uint64_t no_room = 0;
  std::uint64_t retries = 0; // starts of a scanner that failed, or had no memory

  // The lines that somebody typed and nobody gets.
  [[nodiscard]] std::uint64_t dropped() const noexcept { return too_long + damaged + no_room; }
};

// What usb::keyboards makes of the keys for `any_scanner`: whole lines, which wait.
class typed_lines {
public:
  // How many characters may wait, an Enter counted with each line.
  static constexpr std::size_t room = 1024;
  // The longest line: a Code 128 or a Data Matrix of a parcel is far shorter.
  static constexpr std::size_t most_characters = 128;
  // How long what is typed may still be the rest of a line that began before.
  static constexpr time::duration settle = time::seconds(1);
  // The line that a scanner is typing, in its task.
  struct part {
    std::array<char, most_characters> text{};
    std::uint8_t length = 0;
    bool untouched = true; // no key came since it was plugged in
    bool damaged = false, too_long = false;
    time::instant settled{};  // from then on a line that begins is a new one
    std::uint64_t faults = 0; // of its keyboard, that were seen
  };

  // The characters that wait, their Enters with them.
  [[nodiscard]] std::size_t waiting() const noexcept { return count_; }
  [[nodiscard]] bool empty() const noexcept { return count_ == 0; }
  // Copies the oldest line that `into` has room for, and drops the longer ones before it.
  std::optional<std::string_view> next(std::span<char> into) noexcept;
  void forget() noexcept { count_ = 0; }

  // --- for usb::keyboards ---
  static void begun(part& of, time::instant now) noexcept { of.settled = now + settle; }
  template <class Keyboard, class T>
  void take(part& of, socket at, Keyboard& from, T& timers) noexcept;
  void gone(const part& of) noexcept;

  scanner_stats stats{};

private:
  void finish(part& of) noexcept;

  std::array<char, room> text_{};
  std::size_t first_ = 0, count_ = 0;
};

// The scanners (above) on the controller `H`. start(), close(), count() and stats() are
// detail::typed_alone's.
template <watched_controller H, io::timer_service T>
class any_scanner : public detail::typed_alone<H, T, typed_lines> {
public:
  // All of them outlive the object, which is closed before it is destroyed.
  template <class Pool>
  any_scanner(H& controller, T& timers, Pool& buffers) noexcept
      : detail::typed_alone<H, T, typed_lines>(controller, timers, buffers) {}

  // The next good line, without its Enter, in `room`, which lives and stays untouched while the
  // answer is used. One task at a time: a second one panics. Two coroutine frames while it waits.
  // Throws: `state_conflict` (closed) before start(), after close(), and when the controller has
  // stopped, once the lines that wait are taken; `out_of_space` for a refused frame.
  task<std::string_view> read_line(std::span<char> room) {
    return this->template next<std::string_view>(take{room}, {});
  }
  // The same until `stop`, and then an empty optional.
  task<std::optional<std::string_view>> read_line(std::span<char> room, io::cancel_token stop) {
    return this->template next<std::optional<std::string_view>>(take{room}, stop);
  }

  // Drops the lines that wait: after a question to a person, for example, whose answer is still to
  // be typed. They are not counted.
  void forget() noexcept { this->typed().forget(); }

private:
  struct take {
    std::span<char> room;
    std::optional<std::string_view> operator()(typed_lines& typed) const noexcept {
      return typed.next(room);
    }
  };
};

// `usb::any_scanner scanner(controller, time, buffers);`
template <class H, class T, class Pool>
any_scanner(H&, T&, Pool&) -> any_scanner<H, T>;

} // namespace vtr::usb

#include <vtr/usb/detail/any_scanner_impl.hpp> // IWYU pragma: export

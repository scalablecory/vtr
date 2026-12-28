// Barcode scanners, card readers and number pads, as one object that gives lines (decision 0273).
// To a computer all of them are keyboards, which type a number and press Enter:
//
//   static usb::any_scanner scanner(controller, time);
//   scanner.start();
//   std::array<char, 48> room;
//   for (;;) {
//     const auto line = co_await scanner.read_line(room);
//     if (line.good())
//       take(line.text());
//     else
//       show("Please scan that again.");
//   }
//
// It is every scanner that is plugged in, in any socket, now or later. A good line is whole and as
// it was typed, by one scanner: each has a line of its own until its Enter, so two that type at
// once never mix. A line of which something is missing or uncertain is never given: read_line()
// says in its place, and in its turn, that there was one, so that somebody can be asked to scan
// again. why() says why:
//
//   too_long    more than most_characters, or more than read_line() has room for.
//   damaged     a report was lost or in error; a key that types no character that is known here, or
//               one with Control, Alt or the like held (some scanners type a character's number
//               so); two keys in one report, whose order nobody can tell; a scanner that was pulled
//               out in the middle; and the first line of one that began to type within `settle` of
//               being plugged in, or of start(): it may be the rest of a number, even if it is only
//               an Enter.
//   unfinished  no Enter came within `patience` of the last character. A scanner has to be set to
//               send one after each code, as most are when they are new.
//   no_room     `room` characters of lines were waiting already, and nobody read them.
//   missed      there may have been a line, or several, of which nothing came: two reports and more
//               were lost while nobody was known to type. Often there was none: the line before it
//               is whole and was given, and a scanner that is pulled out at rest looks like this
//               too. A program that asks for the last lines again must know those that it has.
//
// A damaged line is told at its Enter, or `settle` after its last character or the first report
// that was lost of it: the Enter may be what was lost. What follows up to the next Enter is taken
// for the rest of it, so two lines of which the first lost its Enter are told as one. Only when the
// same `fewest_again` characters or more are typed again after that, and an Enter, is that the
// line: whoever is asked to scan again does so once. A report that is lost while nobody types
// counts against the line that begins within `patience` of it, as its first character may be what
// it was. If none begins then, only stats().faults tells of it. While a scanner cannot be read at
// all, that is told again every `patience`.
//
// A read that fails is not yet a report that was lost: where the controller can tell the two apart
// (host.hpp, "in_doubt"), the next report says so, and a line of which nothing was lost is good.
// When a second read fails before that, it counts as lost.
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
#include <utility>
#include <vtr/core/intrusive.hpp>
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

// Why a line is not given (above).
enum class line_loss : std::uint8_t { none, too_long, damaged, unfinished, no_room, missed };
// `why` in words for the person who scans. "One" is a scan: more than one can be meant.
[[nodiscard]] constexpr const char* describe(line_loss why) noexcept {
  switch (why) {
  case line_loss::none:
    break;
  case line_loss::too_long:
    return "one was too long";
  case line_loss::damaged:
    return "a part of one was lost";
  case line_loss::unfinished:
    return "no Enter came after one";
  case line_loss::no_room:
    return "too many were waiting";
  case line_loss::missed:
    return "one may have been missed";
  }
  return "";
}

// What read_line() gives: a line, or that there was one which nobody gets.
class scanned_line {
public:
  explicit constexpr scanned_line(std::string_view text) noexcept : text_(text) {}
  explicit constexpr scanned_line(line_loss why) noexcept : why_(why) {}

  [[nodiscard]] constexpr bool good() const noexcept { return why_ == line_loss::none; }
  // Its characters, without the Enter, in read_line()'s room. Empty when it is not good.
  [[nodiscard]] constexpr std::string_view text() const noexcept { return text_; }
  [[nodiscard]] constexpr line_loss why() const noexcept { return why_; }

private:
  std::string_view text_{};
  line_loss why_ = line_loss::none;
};

// What `any_scanner` counts: lines, and by why it dropped them (above).
struct scanner_stats {
  std::uint64_t lines = 0; // that were whole and good, and had room to wait
  std::uint64_t too_long = 0;
  std::uint64_t damaged = 0;
  std::uint64_t unfinished = 0;
  std::uint64_t no_room = 0;
  std::uint64_t missed = 0; // times that there may have been one: not among dropped()
  std::uint64_t faults = 0; // reports that were lost or in error, one by one: also those that hid
                            // no line and that nobody is told of. If it grows for days, look at
                            // the cable
  std::uint64_t doubts = 0; // reads that failed and may have lost no report. If it grows, something
                            // keeps the program's loop too long
  std::uint64_t retries = 0; // starts of a scanner that failed, or had no memory

  // The lines that somebody typed and nobody gets.
  [[nodiscard]] std::uint64_t dropped() const noexcept {
    return too_long + damaged + unfinished + no_room;
  }
};

// What usb::keyboards makes of the keys for `any_scanner`: whole lines, which wait.
class typed_lines {
public:
  // How many characters may wait, an Enter counted with each line.
  static constexpr std::size_t room = 1024;
  // The longest line: a Code 128 or a Data Matrix of a parcel is shorter.
  static constexpr std::size_t most_characters = 128;
  // The shortest line that is taken for the one before it, typed again. The rest of a long number
  // would have to repeat its beginning to pass for that.
  static constexpr std::size_t fewest_again = 6;
  // How long what is typed may still belong to what came before.
  static constexpr time::duration settle = time::seconds(1);
  // How long a line without a fault may pause: somebody types a number by hand.
  static constexpr time::duration patience = time::seconds(10);

  // The line that a scanner is typing, in its task.
  struct part : auto_unlink_hook { // of open_, while somebody is still to be told of it
    [[nodiscard]] bool lost() const noexcept { return damaged || too_long; }
    // Whether what was refused was typed again, whole.
    [[nodiscard]] bool again() const noexcept {
      return clean && refused >= fewest_again && length == 2 * refused &&
             std::string_view(text.data(), refused) ==
                 std::string_view(text.data() + refused, refused);
    }
    // Why it is one that nobody gets.
    [[nodiscard]] line_loss why() const noexcept {
      return !damaged ? (too_long ? line_loss::too_long : line_loss::unfinished)
             : fresh  ? line_loss::damaged
                      : line_loss::missed;
    }

    std::array<char, most_characters> text{};
    std::uint8_t length = 0;
    std::uint8_t refused = 0; // how much of `text` was there when it was last told as damaged
    bool clean = false;       // nothing was lost or unclear since then
    bool untouched = true;    // no key came since it was plugged in
    bool begun = false;       // something came of it: a character, or two faults close together
    bool typed = false;       // a character came of it: then `begun` is set too
    bool fresh = false;       // one came since it was told as lost: then `typed` is set too
    bool told = false;        // as lost, and nothing came since, not even a fault
    bool damaged = false, too_long = false;
    time::instant settled{};  // from then on a line that begins is a new one
    time::instant last{};     // when something of it, or a fault, came last
    time::instant due{};      // while it is in open_: when it is told without an Enter
    std::uint64_t faults = 0; // of its keyboard, that were seen
    std::uint64_t doubts = 0; // the same
    std::uint64_t packets = 0;
    bool in_doubt = false; // one of its reads failed, and no packet came since that says more
  };

  [[nodiscard]] bool empty() const noexcept { return count_ == 0 && !news_; }
  // The oldest of what waits: a line in `into`, or that one was lost.
  std::optional<scanned_line> next(std::span<char> into) noexcept;
  // Drops the lines that wait.
  void forget() noexcept { count_ = 0; }
  // What has to be told by `now` for want of an Enter, before next().
  void look(time::instant now) noexcept;
  // When look() has something to do, if nothing more is typed.
  [[nodiscard]] time::instant due() noexcept;

  // --- for usb::keyboards ---
  static void begun(part& of, time::instant now) noexcept { of.settled = now + settle; }
  template <class Keyboard, class T>
  void take(part& of, socket at, Keyboard& from, T& timers) noexcept;
  void gone(const part& of) noexcept;

  scanner_stats stats{};

private:
  // A good line leaves the last place free: there the one after it is told as lost.
  static constexpr std::size_t places = room + 1;

  void put(char c) noexcept { text_[(first_ + count_++) % places] = c; }
  void fault(part& of, time::instant now) noexcept;
  void type(part& of, char c, bool clear) noexcept;
  void went_on(part& of, time::instant was_due) noexcept;
  void finish(part& of) noexcept;
  void lose(line_loss why) noexcept;

  // Lines, each with its '\n', and for each that was lost its line_loss as a character.
  std::array<char, places> text_{};
  std::size_t first_ = 0, count_ = 0;
  intrusive_list<part> open_{};
  bool news_ = false; // look()'s time may have changed
};

// The scanners (above) on the controller `H`. start(), close(), count() and stats() are
// detail::typed_alone's.
template <watched_controller H, io::timer_service T, class Buffers = detail::not_its_own>
class any_scanner : public detail::typed_alone<H, T, typed_lines, Buffers> {
  using alone = detail::typed_alone<H, T, typed_lines, Buffers>;

public:
  // It takes its buffers from the page heap. Both outlive the object, which is closed before it is
  // destroyed.
  any_scanner(H& controller, T& timers) noexcept
    requires(Buffers::owned)
      : alone(controller, timers) {}
  // The same with the program's `buffers`, which outlive it too: of 2 KB, which every device's
  // descriptors fit.
  template <class Pool>
  any_scanner(H& controller, T& timers, Pool& buffers) noexcept
      : alone(controller, timers, buffers) {}

  // The next line, in `room`, which lives and stays untouched while the answer is used, or that one
  // was lost. One task at a time: a second one panics. Two coroutine frames while it waits.
  // Throws: `state_conflict` (closed) before start(), after close(), and when the controller has
  // stopped, once the lines that wait are taken; `out_of_space` for a refused frame.
  task<scanned_line> read_line(std::span<char> room) {
    return this->template next<scanned_line>(take{room}, {});
  }
  // The same until `stop`, and then an empty optional.
  task<std::optional<scanned_line>> read_line(std::span<char> room, io::cancel_token stop) {
    return this->template next<std::optional<scanned_line>>(take{room}, stop);
  }

  // Drops the lines that wait: after a question to a person, for example, whose answer is still to
  // be typed. They are not counted.
  void forget() noexcept { this->typed().forget(); }

private:
  struct take {
    std::span<char> room;
    std::optional<scanned_line> operator()(typed_lines& typed) const noexcept {
      return typed.next(room);
    }
  };
};

// `usb::any_scanner scanner(controller, time);`
template <class H, class T>
any_scanner(H&, T&) -> any_scanner<H, T, detail::its_own_buffers>;
template <class H, class T, class Pool>
any_scanner(H&, T&, Pool&) -> any_scanner<H, T>;

} // namespace vtr::usb

#include <vtr/usb/detail/any_scanner_impl.hpp> // IWYU pragma: export

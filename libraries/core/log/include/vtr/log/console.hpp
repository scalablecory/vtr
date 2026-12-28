// The console sink (decision 0108 item 23): one line per record on a text console,
//
//   12:04:31.207 I dhcp lease 10.0.2.15 for 86400s
//   +2.051 W log  dropped 3 records on core 0
//
// An operation's records (vtr/log/operation.hpp; decision 0244 item 10) are lines tied by
// id: a mark, the id, an end's elapsed time, the message, and a start's parent:
//
//   +1.204 I http > #41 GET /now from 192.168.100.31
//   +1.205 I dns  > #42 lookup upstream.test (in #41)
//   +1.219 I dns  < #42 (14 ms) 192.168.100.1
//   +1.220 I http ~ #41 fetching upstream.test
//   +1.247 I http < #41 (43 ms) 200
//   +3.250 W ntp  x #43 (2.0 s) no reply
//
// text_grid's log_sink (libraries/media/text-grid/src/log_sink.cpp) draws the same parts:
// change both.
//
// The line's format is mirrored in tools/test-runner/screen_text.py's CONSOLE_LINE (the
// QEMU tests' screen replay): change both.
//
// The time is UTC `HH:MM:SS.mmm` once the host has given a wall-clock offset (set_utc_offset, after
// an NTP synchronization), `~HH:MM:SS.cc` while the offset it gave is approximate (a sink with
// `Marks`: set_approximate_utc_offset, a real-time clock's time before NTP's), and the uptime
// `+S.mmm` since `console_options::uptime_origin` with neither, each as it was when the record was
// logged (line_clock); then the level's letter, the category padded to four columns, and the
// message (vtr/log/text.hpp: fields substituted, their texts escaped). With `colors`, ANSI SGR
// sequences colour the level letter by level, the category by its palette colour, and a warning's
// or error's message by its level; each coloured part is followed by SGR 0, so a colour never leaks
// into the next part or line. A status (site::quiet) is no line; an aside (site::aside) is one
// only with `console_options::asides` (the web host's live log sets it). A wait (an aside
// marked site::wait, decision 0244 amendment A4) is `= #41 text` with its deadline as the time
// left at the record's instant (`= #41 DNS answer from 10.0.0.1, 1.8 s left`; `, due` once
// past), and its end `= #41 resumed`: the dashboard's zones (examples/hello-web/zones.js) read
// them; change both.
//
// The output is the host's: anything with `void write(std::string_view) noexcept`, the
// images' serial console (`x86_64::serial_console`, `aarch64`'s) or vtr/log/linux.hpp's
// stderr (hal/linux/log-linux, which also decides `colors` from isatty and NO_COLOR). A
// line goes out in pieces of at most `console_chunk` bytes; nothing allocates.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>
#include <vtr/log/record.hpp>
#include <vtr/log/text.hpp>
#include <vtr/time/time.hpp>

namespace vtr::log {

inline constexpr std::size_t console_chunk = 128;

// How a console sink prints.
struct console_options {
  bool colors = false;           // ANSI SGR colours (a terminal that is asked for them)
  bool asides = false;           // a line for each aside too (site::aside), as a feed prints
  time::instant uptime_origin{}; // the instant printed as +0.000
};

// The SGR parameter of palette colour `color` (0 to 15) as a foreground: 30 to 37, 90 to 97.
constexpr unsigned sgr_foreground(std::uint8_t color) noexcept {
  return color < 8 ? 30u + color : 90u + (color & 7u);
}
// The palette colour of a level's letter and of a warning's or error's message.
constexpr std::uint8_t level_color(level lvl) noexcept {
  constexpr std::uint8_t colors[] = {8, 7, 14, 11, 9}; // debug grey .. error bright red
  return colors[static_cast<std::uint8_t>(lvl) % 5];
}

// `value`'s last `count` (at most 3) decimal digits, zero-padded: the fixed-width parts of
// a time, written in place.
template <text_out O>
void write_digits(O& out, std::uint64_t value, std::size_t count) noexcept {
  char digits[3];
  for (std::size_t k = count; k > 0; --k) {
    digits[k - 1] = static_cast<char>('0' + value % 10);
    value /= 10;
  }
  out.write(std::string_view(digits, count));
}

// UTC's time of day at `utc` (POSIX time as an instant; one before 1970 is taken as
// midnight) as `HH:MM:SS.` and the fraction: milliseconds, or centiseconds when
// `Centiseconds`. Inlined into each caller, as one body each: out of line it costs a program
// that never prints the approximate stamp a call and a branch per line.
template <bool Centiseconds, text_out O>
[[gnu::always_inline]] inline void write_time_of_day(O& out, time::instant utc) noexcept {
  const std::uint64_t ms = utc.ns > 0 ? static_cast<std::uint64_t>(utc.ns) / 1'000'000 : 0;
  const std::uint64_t day_ms = ms % 86'400'000;
  write_digits(out, day_ms / 3'600'000, 2);
  out.write(":");
  write_digits(out, day_ms / 60'000 % 60, 2);
  out.write(":");
  write_digits(out, day_ms / 1000 % 60, 2);
  out.write(".");
  if constexpr (Centiseconds)
    write_digits(out, day_ms % 1000 / 10, 2);
  else
    write_digits(out, day_ms % 1000, 3);
}

// A line's time as the console prints it (the header comment): UTC `HH:MM:SS.mmm` when
// `utc_minus_monotonic` is set (an instant before 1970 is taken as 00:00:00.000), else the
// uptime `+S.mmm` since `uptime_origin` (`-S.mmm` before it). The display's sink
// (text_grid::log_sink) prints the same.
template <text_out O>
void write_timestamp(O& out, time::instant at, time::instant uptime_origin,
                     const std::optional<time::duration>& utc_minus_monotonic) noexcept {
  if (utc_minus_monotonic) {
    write_time_of_day<false>(out, at + *utc_minus_monotonic);
    return;
  }
  const time::duration up = at - uptime_origin;
  out.write(up.ns < 0 ? "-" : "+");
  const std::uint64_t mag =
      up.ns < 0 ? 0 - static_cast<std::uint64_t>(up.ns) : static_cast<std::uint64_t>(up.ns);
  const std::uint64_t ms = mag / 1'000'000;
  write_unsigned(out, ms / 1000);
  out.write(".");
  write_digits(out, ms % 1000, 3);
}

// A line's time as an approximate UTC (decision 0108 amendment A4: a real-time clock's,
// which nothing synchronized): `~HH:MM:SS.cc`, the mark and centiseconds, as wide as
// write_timestamp's `HH:MM:SS.mmm`, so the columns after it stay where they are (an instant
// before 1970 is taken as 00:00:00.00). The display's sink prints the same.
template <text_out O>
void write_approximate_timestamp(O& out, time::instant at,
                                 time::duration utc_minus_monotonic) noexcept {
  out.write("~");
  write_time_of_day<true>(out, at + utc_minus_monotonic);
}

// A sink's time state with approximate UTC (`Marks`): whether the UTC offset it holds is
// approximate. Without `Marks`, an empty base (no field, no branch: a host that never has
// an approximate time pays nothing for one).
template <bool Marks>
struct approximate_flag {};
// With `Marks`: the flag itself.
template <>
struct approximate_flag<true> {
  bool approximate = false; // the offset is an RTC's (set_approximate_utc_offset)
};

// A sink's clock for its lines' times: the UTC offset in force (with `Marks`, and whether
// it is approximate) and the instant from which it holds, and the one before it. A record
// logged before the last change, still in the log's rings or in a sending sink's send when
// the host made the change, is printed with the offset before it: a line shows the time
// the host had when it was logged, whenever a sink prints it. So two sinks print one record
// alike (a console paced by its UART prints it later than a display draws it), and a line
// logged with a real-time clock's time keeps its mark. One change back: a record that
// waits through two changes is printed with the one before the last.
template <bool Marks>
class line_clock {
public:
  // From `since` (the logger clock's instant of the change), lines show UTC
  // (`utc_minus_monotonic`: UTC's nanoseconds since 1970 minus the logger clock's instant
  // at the same moment), or the uptime when it is unset; with `Marks`, marked approximate
  // when `approximate` (ignored without).
  void set(const std::optional<time::duration>& utc_minus_monotonic, bool approximate,
           time::instant since) noexcept {
    before_ = now_;
    now_.utc = utc_minus_monotonic;
    if constexpr (Marks)
      now_.approximate = approximate;
    else
      (void)approximate;
    since_ = since;
  }
  // Whether a record logged at `at` is printed with the last change's offset (else with the
  // one before): a sink that keeps more state per change picks it the same way.
  [[nodiscard]] bool after_change(time::instant at) const noexcept { return !(at < since_); }
  // The offset in force when a record was logged at `at` (unset: the uptime).
  [[nodiscard]] const std::optional<time::duration>& utc_at(time::instant at) const noexcept {
    return after_change(at) ? now_.utc : before_.utc;
  }
  // Writes the time of a record logged at `at` with the offset in force then:
  // write_approximate_timestamp while it is approximate, else write_timestamp.
  template <text_out O>
  void write(O& out, time::instant at, time::instant uptime_origin) const noexcept {
    const offset& in_force = after_change(at) ? now_ : before_;
    if constexpr (Marks) {
      if (in_force.approximate && in_force.utc) {
        write_approximate_timestamp(out, at, *in_force.utc);
        return;
      }
    }
    write_timestamp(out, at, uptime_origin, in_force.utc);
  }

private:
  // An offset and, with `Marks`, whether it is approximate.
  struct offset : approximate_flag<Marks> {
    std::optional<time::duration> utc; // unset: the uptime
  };
  offset now_{};          // in force from since_; set by set()
  offset before_{};       // in force before since_; the previous now_
  time::instant since_{}; // when now_ took over
};

// Columns the console and the display pad a category's name to.
inline constexpr std::size_t category_columns = 4;

// The mark before an operation record's id (decision 0244 item 10): `>` a start, `~` a
// progress, `<` a done or cancelled end, `x` a failed one. ASCII, so the serial console,
// the display's font and tools/test-runner/screen_text.py all read it; change them together.
constexpr std::string_view operation_marker(kind what) noexcept {
  switch (what) {
  case kind::start:
    return ">";
  case kind::progress:
    return "~";
  case kind::failed:
    return "x";
  default:
    return "<";
  }
}
// The palette colour of that mark: a start bright white, a progress grey, done green,
// failed red, cancelled yellow.
constexpr std::uint8_t kind_color(kind what) noexcept {
  switch (what) {
  case kind::start:
    return 15;
  case kind::done:
    return 10;
  case kind::failed:
    return 9;
  case kind::cancelled:
    return 11;
  default:
    return 8;
  }
}

// An operation's elapsed time as the console and the display print it after its end's id:
// whole microseconds below a millisecond ("312 us"), milliseconds with one decimal below
// ten ("2.3 ms"), whole milliseconds below a second ("23 ms"), then seconds with one decimal
// ("4.0 s"); each truncated toward zero, a negative one as zero.
template <text_out O>
void write_elapsed(O& out, time::duration took) noexcept {
  const std::uint64_t ns = took.ns > 0 ? static_cast<std::uint64_t>(took.ns) : 0;
  // The unit's nanoseconds, whether a tenth follows, and the unit: one write of each part,
  // so the writer is inlined once.
  std::uint64_t unit_ns = 1'000'000'000;
  bool tenth = true;
  std::string_view unit = " s";
  if (ns < 1'000'000) {
    unit_ns = 1000;
    tenth = false;
    unit = " us";
  } else if (ns < 1'000'000'000) {
    unit_ns = 1'000'000;
    tenth = ns < 10'000'000;
    unit = " ms";
  }
  write_unsigned(out, ns / unit_ns);
  if (tenth) {
    out.write(".");
    write_digits(out, ns / (unit_ns / 10) % 10, 1);
  }
  out.write(unit);
}

// A writing sink that prints each record as a line on `Out` (the header comment). With
// `Marks`, it can also print an approximate UTC (set_approximate_utc_offset). Each setter
// takes the logger clock's instant of the change: a record logged before it is printed
// with the offset before (line_clock).
template <text_out Out, bool Marks = false>
class console_sink {
  using target = std::remove_reference_t<Out>;

public:
  console_sink(Out out, console_options opts) noexcept
      : out_(static_cast<Out&&>(out)), opts_(opts) {}

  // From `since` on, lines show UTC: `utc_minus_monotonic` is UTC's nanoseconds since 1970
  // minus the logger clock's instant at the same moment.
  void set_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept {
    clock_.set(utc_minus_monotonic, false, since);
  }
  // From `since` on, lines show UTC marked approximate (write_approximate_timestamp), until
  // set_utc_offset or clear_utc_offset.
  void set_approximate_utc_offset(time::duration utc_minus_monotonic, time::instant since) noexcept
    requires Marks
  {
    clock_.set(utc_minus_monotonic, true, since);
  }
  // From `since` on, lines show the uptime (the wall clock was lost).
  void clear_utc_offset(time::instant since) noexcept { clock_.set(std::nullopt, false, since); }

  void write(const record& rec) noexcept;
  // Whether write prints a line for `rec`: not for a status (site::quiet), nor for an aside
  // without `console_options::asides`. A queue before the sink (queued.hpp) asks it, so
  // what prints nothing takes no slot.
  [[nodiscard]] bool prints(const record& rec) const noexcept {
    return !rec.where->quiet && (!rec.where->aside || opts_.asides);
  }

  [[nodiscard]] target& out() noexcept { return out_; }
  [[nodiscard]] const console_options& options() const noexcept { return opts_; }

private:
  // Collects a line's pieces and passes them on in chunks.
  class line {
  public:
    explicit line(target& out) noexcept : out_(&out) {}
    line(const line&) = delete;
    line& operator=(const line&) = delete;
    ~line() { flush(); }
    void write(std::string_view piece) noexcept {
      while (!piece.empty()) {
        if (used_ == console_chunk)
          flush();
        const std::size_t room = console_chunk - used_;
        const std::size_t n = piece.size() < room ? piece.size() : room;
        for (std::size_t i = 0; i < n; ++i)
          buf_[used_ + i] = piece[i];
        used_ += n;
        piece.remove_prefix(n);
      }
    }
    void flush() noexcept {
      if (used_ != 0)
        out_->write(std::string_view(buf_, used_));
      used_ = 0;
    }

  private:
    target* out_;
    std::size_t used_ = 0; // bytes of buf_ not yet passed on
    char buf_[console_chunk];
  };

  void sgr(line& ln, unsigned code) const noexcept;

  Out out_;
  console_options opts_;
  line_clock<Marks> clock_; // the lines' times; changed by the setters
};

template <text_out Out, bool Marks>
void console_sink<Out, Marks>::sgr(line& ln, unsigned code) const noexcept {
  if (!opts_.colors)
    return;
  ln.write("\x1b[");
  write_unsigned(ln, code);
  ln.write("m");
}

template <text_out Out, bool Marks>
void console_sink<Out, Marks>::write(const record& rec) noexcept {
  if (!prints(rec)) // a status, or an aside where none is asked for: no line
    return;
  line ln(out_);
  clock_.write(ln, rec.at, opts_.uptime_origin);
  ln.write(" ");
  sgr(ln, sgr_foreground(level_color(rec.lvl())));
  const char letter = level_letter(rec.lvl());
  ln.write(std::string_view(&letter, 1));
  sgr(ln, 0);
  ln.write(" ");
  sgr(ln, sgr_foreground(rec.cat().color & 15u));
  const std::string_view name = rec.cat().text();
  ln.write(name);
  sgr(ln, 0);
  for (std::size_t pad = name.size(); pad < category_columns; ++pad)
    ln.write(" ");
  ln.write(" ");
  const log::kind k = rec.kind();
  const wait_mark wait = rec.where->wait;
  if (of_operation(k)) {
    sgr(ln, sgr_foreground(kind_color(k)));
    ln.write(wait == wait_mark::none ? operation_marker(k) : std::string_view("="));
    sgr(ln, 0);
    ln.write(" #");
    write_unsigned(ln, rec.op_id());
    ln.write(" ");
    if (ends_operation(k)) {
      ln.write("(");
      write_elapsed(ln, rec.at - rec.started());
      ln.write(") ");
    }
  }
  const bool loud = rec.lvl() >= level::warning;
  if (loud)
    sgr(ln, sgr_foreground(level_color(rec.lvl())));
  write_message(ln, rec);
  if (wait == wait_mark::until) { // a deadline already past is due, never "0 us left"
    if (rec.wait_left().ns > 0) {
      ln.write(", ");
      write_elapsed(ln, rec.wait_left());
      ln.write(" left");
    } else {
      ln.write(", due");
    }
  }
  if (loud)
    sgr(ln, 0);
  if (k == log::kind::start && rec.parent() != 0) {
    ln.write(" (in #");
    write_unsigned(ln, rec.parent());
    ln.write(")");
  }
  ln.write("\n");
}

} // namespace vtr::log

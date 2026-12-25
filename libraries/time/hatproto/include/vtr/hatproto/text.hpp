// The HAT's text sentences on the UART (design/hardware/gpsdo-hat-protocol.md, "Text
// sentences (UART)"): formatters for $PVTRT, $PVTRS and $PVTRX, and the $PVTRC command
// line, formatted and parsed. A sentence is `$`, comma-separated fields, `*`, the XOR of
// every character between `$` and `*` as two uppercase hex digits, and CR LF; at most 82
// characters in all, as NMEA 0183 allows. Field formats are the document's "Text field
// formats".
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/charconv/integer.hpp>
#include <vtr/hatproto/error.hpp>
#include <vtr/hatproto/payloads.hpp>
#include <vtr/timebase/timescale.hpp>
#include <vtr/timebase/units.hpp>

namespace vtr::hatproto {

inline constexpr std::size_t max_sentence = 82; // '$' to LF

// A UTC time as broken down by the HAT (second 60 is a leap second).
struct utc_time {
  std::uint16_t year = 2000; // 2000 to 9999
  std::uint8_t month = 1, day = 1, hour = 0, minute = 0, second = 0;
};

// The same moment as timebase has it, for timebase::format and its table of leap seconds. A
// date that no calendar has gives a moment without a meaning; the text reader takes none.
constexpr timebase::utc_time in_utc(const utc_time& time) noexcept {
  const bool leap = time.second == 60;
  return {.posix = timebase::days_from_civil(time.year, time.month, time.day) * 86400 +
                   time.hour * 3600 + time.minute * 60 + (leap ? 59 : time.second),
          .fraction = 0,
          .leap = leap};
}

// $PVTRT: once a second, after the receiver's sentences for that second.
struct pvtrt {
  utc_time time; // of the second's PPS edge
  hatproto::mode mode = hatproto::mode::warm_up;
  std::optional<scaled_ns> gnss_offset; // each edge's offset from ensemble time; empty if
  std::optional<scaled_ns> ocxo_offset; // the edge was not seen
  std::optional<scaled_ns> ensemble_offset;
  std::optional<std::uint64_t> sigma; // ensemble time, one standard deviation, scaled ns

  // The same in units: see epoch's. Nothing for a pulse that did not come, and for a
  // figure of 10 ms or more, which the text cannot say.
  [[nodiscard]] constexpr timebase::utc_time utc() const noexcept { return in_utc(time); }
  [[nodiscard]] constexpr std::optional<timebase::fine_duration> good_to() const noexcept {
    return sigma ? std::optional(nineteen_in_twenty(*sigma)) : std::nullopt;
  }
  [[nodiscard]] constexpr std::optional<timebase::offset> gnss_pulse() const noexcept {
    return gnss_offset ? std::optional(pulse_at(*gnss_offset)) : std::nullopt;
  }
  [[nodiscard]] constexpr std::optional<timebase::offset> ocxo_pulse() const noexcept {
    return ocxo_offset ? std::optional(pulse_at(*ocxo_offset)) : std::nullopt;
  }
  [[nodiscard]] constexpr std::optional<timebase::offset> ensemble_pulse() const noexcept {
    return ensemble_offset ? std::optional(pulse_at(*ensemble_offset)) : std::nullopt;
  }
};

// Alarms of $PVTRS (the HAT's own; the receiver's are in the binary `receiver` frame).
namespace hat_alarm {
inline constexpr std::uint32_t antenna = 1u << 0;        // the receiver reports an antenna fault
inline constexpr std::uint32_t no_gnss_pps = 1u << 1;    // no GNSS PPS this second
inline constexpr std::uint32_t efc_limit = 1u << 2;      // the OCXO's control is at a rail
inline constexpr std::uint32_t temperature = 1u << 3;    // OCXO temperature out of range
inline constexpr std::uint32_t holdover_limit = 1u << 4; // holdover past its error budget
} // namespace hat_alarm

// The alarm that a person should see to first, in words, or "all is well".
[[nodiscard]] constexpr const char* describe_alarms(std::uint32_t alarms) noexcept {
  if ((alarms & hat_alarm::antenna) != 0)
    return "the receiver says that something is wrong with the antenna or its cable";
  if ((alarms & hat_alarm::no_gnss_pps) != 0)
    return "no pulse from GPS: does the antenna see the sky?";
  if ((alarms & hat_alarm::holdover_limit) != 0)
    return "it has been on its own for longer than it can keep the time well";
  if ((alarms & hat_alarm::efc_limit) != 0)
    return "the quartz cannot be pulled any further: it has aged, or is defective";
  if ((alarms & hat_alarm::temperature) != 0)
    return "the quartz is too warm or too cold";
  return alarms == 0 ? "all is well" : "an alarm that this program does not know";
}

// $PVTRS: every 10 s and on any change.
struct pvtrs {
  hatproto::mode mode = hatproto::mode::warm_up;
  std::uint8_t fix = 1;                     // as NMEA GSA: 1 none, 2 2D, 3 3D
  std::uint8_t satellites = 0;              // used in the fix, 0 to 99
  std::uint16_t receiver_resets = 0;        // since the HAT started
  std::optional<std::uint64_t> holdover_1h; // expected error after 1 h of holdover, scaled ns
  std::optional<std::int32_t> ocxo_temperature_mc; // milli-degrees Celsius, -100000 to 200000
  std::uint32_t coarse = 0, fine = 0;              // control codes
  std::uint32_t alarms = 0;                        // hat_alarm:: bits
};

// $PVTRX: once a second while the Pi clock is measured.
struct pvtrx {
  utc_time time;  // the second (only hour, minute and second are written)
  pi_count count; // the Pi-clock count when that second began in ensemble time
};

// A $PVTRC line: a command name and its arguments. The views point into the parsed line.
struct command {
  static constexpr std::size_t max_args = 8;
  static constexpr std::size_t max_name = 16;
  std::string_view name;
  std::uint8_t arg_count = 0;
  std::array<std::string_view, max_args> args{};
};

namespace detail {

constexpr char hex_digit(unsigned v) noexcept {
  return static_cast<char>(v < 10 ? '0' + v : 'A' + (v - 10));
}

constexpr int hex_value(char c) noexcept {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  return -1;
}

// NMEA 0183's reserved characters, which no field may contain.
constexpr bool field_char(char c) noexcept {
  return c >= 0x20 && c <= 0x7e && c != '$' && c != '*' && c != ',' && c != '!' && c != '\\' &&
         c != '^' && c != '~';
}

constexpr bool name_char(char c) noexcept {
  return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// Writes a sentence into `out`, refusing anything past it or past max_sentence.
class sentence {
public:
  constexpr explicit sentence(std::span<char> out) noexcept : out_(out) { raw('$'); }

  constexpr void ch(char c) noexcept {
    sum_ ^= static_cast<unsigned char>(c);
    raw(c);
  }
  constexpr void str(std::string_view s) noexcept {
    for (const char c : s)
      ch(c);
  }
  constexpr void comma() noexcept { ch(','); }
  // `v` in decimal with at least `min_digits` digits (1 to 20), zeros in front.
  constexpr void uint(std::uint64_t v, int min_digits = 1) noexcept {
    char d[charconv::max_integer_chars<std::uint64_t>];
    const std::size_t n = charconv::format_integer(v, d, static_cast<std::size_t>(min_digits));
    for (std::size_t i = 0; i < n; ++i)
      ch(d[i]);
  }
  constexpr void hex32(std::uint32_t v) noexcept {
    for (int s = 28; s >= 0; s -= 4)
      ch(hex_digit((v >> s) & 0xf));
  }
  // A non-negative count of thousandths as `I.FFF`, with a sign if `negative` and nonzero.
  constexpr void milli(std::uint64_t thousandths, bool negative) noexcept {
    if (negative && thousandths != 0)
      ch('-');
    uint(thousandths / 1000);
    ch('.');
    uint(thousandths % 1000, 3);
  }
  constexpr void hhmmss(const utc_time& t) noexcept {
    uint(t.hour, 2);
    uint(t.minute, 2);
    uint(t.second, 2);
  }

  constexpr size_result finish() noexcept {
    const unsigned s = sum_;
    raw('*');
    raw(hex_digit(s >> 4));
    raw(hex_digit(s & 0xf));
    raw('\r');
    raw('\n');
    if (n_ > max_sentence)
      return std::unexpected(error::too_long);
    if (n_ > out_.size())
      return std::unexpected(error::no_room);
    return n_;
  }

private:
  constexpr void raw(char c) noexcept {
    if (n_ < out_.size())
      out_[n_] = c;
    ++n_;
  }

  std::span<char> out_;
  std::size_t n_ = 0;
  unsigned sum_ = 0;
};

// Scaled nanoseconds rounded to thousandths of a ns (half away from zero), or nothing if
// the magnitude reaches 10^7 ns: the text range ("Text field formats").
constexpr std::optional<std::uint64_t> text_ns(std::uint64_t magnitude) noexcept {
  if (magnitude >= (std::uint64_t{1} << 44))
    return std::nullopt;
  const std::uint64_t t = (magnitude * 1000 + 32768) >> 16;
  if (t >= 10'000'000'000ull)
    return std::nullopt;
  return t;
}

constexpr std::uint64_t magnitude(std::int64_t v) noexcept {
  const auto u = static_cast<std::uint64_t>(v);
  return v < 0 ? 0 - u : u;
}

constexpr void signed_ns(sentence& s, const std::optional<scaled_ns>& v) noexcept {
  if (!v)
    return;
  if (const auto t = text_ns(magnitude(*v)))
    s.milli(*t, *v < 0);
}

constexpr bool valid_time(const utc_time& t, bool date) noexcept {
  if (t.hour > 23 || t.minute > 59 || t.second > 60)
    return false;
  if (!date)
    return true;
  return t.year >= 2000 && t.year <= 9999 && t.month >= 1 && t.month <= 12 && t.day >= 1 &&
         t.day <= 31;
}

constexpr char mode_letter(mode m) noexcept {
  constexpr char letters[] = {'W', 'A', 'L', 'H', 'R'};
  return letters[static_cast<std::uint8_t>(m)];
}

// A command's name and arguments out of "NAME[,arg]...", whose characters are checked.
constexpr std::expected<command, error> split_command(std::string_view rest) noexcept {
  command cmd;
  bool first = true;
  for (;;) {
    const std::size_t comma = rest.find(',');
    const std::string_view field = rest.substr(0, comma);
    if (first) {
      if (field.empty() || field.size() > command::max_name)
        return std::unexpected(error::bad_syntax);
      for (const char c : field)
        if (!name_char(c))
          return std::unexpected(error::bad_syntax);
      cmd.name = field;
      first = false;
    } else {
      if (cmd.arg_count == command::max_args)
        return std::unexpected(error::bad_count);
      cmd.args[cmd.arg_count++] = field;
    }
    if (comma == std::string_view::npos)
      break;
    rest = rest.substr(comma + 1);
  }
  return cmd;
}

} // namespace detail

// "$PVTRT,hhmmss,dd,mm,yyyy,M,gnss,ocxo,ens,unc*CS\r\n"
constexpr size_result format_sentence(std::span<char> out, const pvtrt& t) noexcept {
  if (!detail::valid_time(t.time, true) || !valid(t.mode))
    return std::unexpected(error::bad_value);
  detail::sentence s(out);
  s.str("PVTRT,");
  s.hhmmss(t.time);
  s.comma();
  s.uint(t.time.day, 2);
  s.comma();
  s.uint(t.time.month, 2);
  s.comma();
  s.uint(t.time.year, 4);
  s.comma();
  s.ch(detail::mode_letter(t.mode));
  s.comma();
  detail::signed_ns(s, t.gnss_offset);
  s.comma();
  detail::signed_ns(s, t.ocxo_offset);
  s.comma();
  detail::signed_ns(s, t.ensemble_offset);
  s.comma();
  if (t.sigma)
    if (const auto u = detail::text_ns(*t.sigma))
      s.milli(*u, false);
  return s.finish();
}

// "$PVTRS,M,fix,sats,resets,holdover,temp,coarse,fine,alarms*CS\r\n"
constexpr size_result format_sentence(std::span<char> out, const pvtrs& t) noexcept {
  if (!valid(t.mode) || t.fix < 1 || t.fix > 3 || t.satellites > 99)
    return std::unexpected(error::bad_value);
  if (t.ocxo_temperature_mc &&
      (*t.ocxo_temperature_mc < -100000 || *t.ocxo_temperature_mc > 200000))
    return std::unexpected(error::bad_value);
  detail::sentence s(out);
  s.str("PVTRS,");
  s.ch(detail::mode_letter(t.mode));
  s.comma();
  s.uint(t.fix);
  s.comma();
  s.uint(t.satellites, 2);
  s.comma();
  s.uint(t.receiver_resets);
  s.comma();
  if (t.holdover_1h)
    if (const auto h = detail::text_ns(*t.holdover_1h))
      s.milli(*h, false);
  s.comma();
  if (t.ocxo_temperature_mc)
    s.milli(detail::magnitude(*t.ocxo_temperature_mc), *t.ocxo_temperature_mc < 0);
  s.comma();
  s.uint(t.coarse);
  s.comma();
  s.uint(t.fine);
  s.comma();
  s.hex32(t.alarms);
  return s.finish();
}

// "$PVTRX,hhmmss,count,0.ffffff*CS\r\n": the fraction rounded to six decimals, a carry
// into the count when it rounds to 1.
constexpr size_result format_sentence(std::span<char> out, const pvtrx& t) noexcept {
  if (!detail::valid_time(t.time, false))
    return std::unexpected(error::bad_value);
  std::uint64_t cycles = t.count.cycles;
  std::uint64_t micro = (std::uint64_t{t.count.fraction} * 1'000'000 + (1ull << 31)) >> 32;
  if (micro == 1'000'000) {
    if (cycles == UINT64_MAX) {
      micro = 999'999;
    } else {
      ++cycles;
      micro = 0;
    }
  }
  detail::sentence s(out);
  s.str("PVTRX,");
  s.hhmmss(t.time);
  s.comma();
  s.uint(cycles);
  s.comma();
  s.str("0.");
  s.uint(micro, 6);
  return s.finish();
}

// "$PVTRC,NAME[,arg]...*CS\r\n": a command from the Pi, or the HAT's reply (the name
// with "OK", or "ERR" and a reason). Names are 1 to 16 of A-Z and 0-9; arguments are
// printable ASCII without NMEA's reserved characters ($ * , ! \ ^ ~), possibly empty.
constexpr size_result format_command(std::span<char> out, std::string_view name,
                                     std::span<const std::string_view> args) noexcept {
  if (name.empty() || name.size() > command::max_name)
    return std::unexpected(error::bad_value);
  for (const char c : name)
    if (!detail::name_char(c))
      return std::unexpected(error::bad_value);
  if (args.size() > command::max_args)
    return std::unexpected(error::bad_count);
  for (const auto a : args)
    for (const char c : a)
      if (!detail::field_char(c))
        return std::unexpected(error::bad_value);
  detail::sentence s(out);
  s.str("PVTRC,");
  s.str(name);
  for (const auto a : args) {
    s.comma();
    s.str(a);
  }
  return s.finish();
}

// Parses one $PVTRC line, with or without its CR LF (or a lone LF). The checksum is
// required and checked; hex digits of either case are accepted.
constexpr std::expected<command, error> parse_command(std::string_view line) noexcept {
  if (line.ends_with("\r\n"))
    line.remove_suffix(2);
  else if (line.ends_with('\n'))
    line.remove_suffix(1);
  if (line.size() + 2 > max_sentence)
    return std::unexpected(error::too_long);
  constexpr std::string_view head = "$PVTRC,";
  if (!line.starts_with(head))
    return std::unexpected(error::bad_syntax);
  // "*HH" ends the line.
  if (line.size() < head.size() + 3 || line[line.size() - 3] != '*')
    return std::unexpected(error::bad_syntax);
  const int hi = detail::hex_value(line[line.size() - 2]);
  const int lo = detail::hex_value(line[line.size() - 1]);
  if (hi < 0 || lo < 0)
    return std::unexpected(error::bad_syntax);
  const std::string_view body = line.substr(1, line.size() - 4); // between '$' and '*'
  unsigned sum = 0;
  for (const char c : body)
    sum ^= static_cast<unsigned char>(c);
  // Every character must be one a field may hold, or a separator.
  for (const char c : body)
    if (c != ',' && !detail::field_char(c))
      return std::unexpected(error::bad_syntax);
  if (sum != static_cast<unsigned>(hi * 16 + lo))
    return std::unexpected(error::bad_checksum);
  return detail::split_command(body.substr(head.size() - 1));
}

} // namespace vtr::hatproto

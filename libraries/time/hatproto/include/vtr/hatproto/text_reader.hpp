// What the HAT says on its serial line, read: feed the characters as they come, and ask what
// the last one completed.
//
//   hatproto::text_reader hat;
//   if (hat.feed(c))                                       // a line of the board's ended
//     if (const auto* second = hat.as<hatproto::pvtrt>())  // the one for each second
//       ... second->utc(), describe(second->mode), second->good_to() ...
//
// The same wire carries the receiver's own sentences, which are passed over (nmea reads
// them). A line is taken only if it is, letter for letter, what format_sentence() writes for
// its values (the protocol has one spelling for each), so what is read is what was meant. No
// allocation, no I/O; lengths and the checksum are nmea's framer's work.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <variant>

#include <vtr/hatproto/text.hpp>
#include <vtr/nmea/fields.hpp>
#include <vtr/nmea/framer.hpp>

namespace vtr::hatproto {

// What the wire has brought. `damaged` that grows is a loose wire or a wrong speed;
// `refused` that grows, a board whose firmware is not of this version.
struct text_counters {
  std::uint64_t read = 0;    // lines of the board's that were taken
  std::uint64_t other = 0;   // whole sentences of the receiver's
  std::uint64_t refused = 0; // lines of the board's, whole, that make no sense
  std::uint64_t damaged = 0; // cut short, too long, or with a wrong checksum
};

// The reader: see the head of this file. One for as long as the line is open.
class text_reader {
public:
  // True when `next` ended a line of the board's that makes sense; as() then has it.
  constexpr bool feed(char next) noexcept {
    // A line ends with its CR; the LF behind it does not take it away.
    const bool rest = next == '\n' && heard_.index() != 0;
    if (!rest)
      heard_ = std::monostate{};
    framer_.feed_all(std::string_view(&next, 1),
                     [this](const nmea::sentence& framed) noexcept { take(framed); });
    return !rest && heard_.index() != 0;
  }

  // The line that has just ended, until the next one begins, if it is of that kind: pvtrt,
  // pvtrs, pvtrx, or command for the board's answer to one ("BAUD" with "OK"), whose views end
  // with it. Null otherwise.
  template <class T>
  [[nodiscard]] constexpr const T* as() const noexcept {
    return std::get_if<T>(&heard_);
  }

  [[nodiscard]] constexpr text_counters counters() const noexcept {
    text_counters now = counters_;
    now.damaged = framer_.counters().rejected();
    return now;
  }

private:
  using line = std::variant<std::monostate, pvtrt, pvtrs, pvtrx, command>;

  constexpr void take(const nmea::sentence& framed) noexcept {
    const auto split = nmea::parse(framed);
    if (!split || framed.start != '$' || split->manufacturer != "VTR") {
      ++counters_.other;
      return;
    }
    nmea::field_reader fields(split->fields);
    if (split->type == "T")
      keep(framed.body, second(fields), fields);
    else if (split->type == "S")
      keep(framed.body, status(fields), fields);
    else if (split->type == "X")
      keep(framed.body, pi_clock(fields), fields);
    else if (split->type == "C")
      answer(split->fields.text());
    ++(heard_.index() != 0 ? counters_.read : counters_.refused);
  }

  // Keeps `value`, read from `fields`, if its own sentence is the one that came.
  template <class T>
  constexpr void keep(std::string_view body, const T& value,
                      const nmea::field_reader& fields) noexcept {
    std::array<char, max_sentence> again{};
    const auto size = format_sentence(again, value);
    // Without the '$' in front, and "*hh" and the line's end behind.
    if (fields.ok() && size && std::string_view(again.data(), *size).substr(1, *size - 6) == body)
      heard_ = value;
  }

  constexpr void answer(std::string_view words) noexcept {
    for (const char c : words)
      if (c != ',' && !detail::field_char(c))
        return;
    if (const auto said = detail::split_command(words))
      heard_ = *said;
  }

  // Three decimals as a whole number of thousandths, within what the text can say.
  static constexpr nmea::field_value<std::int64_t> thousandths(std::string_view text) noexcept {
    const auto number = nmea::parse_decimal(text);
    if (!number)
      return std::unexpected(number.error());
    if (!*number)
      return std::optional<std::int64_t>{};
    const auto whole = (*number)->at_scale(3);
    constexpr std::int64_t end = 10'000'000'000;
    if (!whole || *whole <= -end || *whole >= end)
      return std::unexpected(nmea::errc::out_of_range);
    return whole;
  }
  static constexpr std::optional<scaled_ns> scaled(nmea::field_reader& fields) noexcept {
    const auto milli = fields.next(thousandths);
    if (!milli)
      return std::nullopt;
    const std::int64_t product = *milli * scaled_ns_per_ns;
    return (product + (product < 0 ? -500 : 500)) / 1000;
  }
  static constexpr std::optional<std::uint64_t> size(nmea::field_reader& fields) noexcept {
    const auto value = scaled(fields);
    return value ? std::optional(static_cast<std::uint64_t>(*value)) : std::nullopt;
  }
  // One that is too large for T is cut, and then keep() finds another line than the one that
  // came; so it does for a size below zero.
  template <class T>
  static constexpr T number(nmea::field_reader& fields) noexcept {
    return static_cast<T>(fields.need(fields.next(nmea::parse_uint64)));
  }
  static constexpr mode letter(nmea::field_reader& fields) noexcept {
    const std::string_view text = fields.raw();
    for (const mode one :
         {mode::warm_up, mode::acquire, mode::lock, mode::holdover, mode::recovery})
      if (text.size() == 1 && text[0] == detail::mode_letter(one))
        return one;
    fields.fail(nmea::errc::bad_value);
    return mode::warm_up;
  }
  static constexpr void clock(nmea::field_reader& fields, utc_time& out) noexcept {
    const auto time = fields.need(fields.next(nmea::parse_time));
    out.hour = static_cast<std::uint8_t>(time.hour);
    out.minute = static_cast<std::uint8_t>(time.minute);
    out.second = static_cast<std::uint8_t>(time.second);
  }

  static constexpr pvtrt second(nmea::field_reader& fields) noexcept {
    pvtrt said;
    clock(fields, said.time);
    said.time.day = number<std::uint8_t>(fields);
    said.time.month = number<std::uint8_t>(fields);
    said.time.year = number<std::uint16_t>(fields);
    // The formatter lets a 31st of February pass; no calendar does.
    if (said.time.month < 1 || said.time.month > 12 ||
        said.time.day > nmea::days_in_month(said.time.year, said.time.month))
      fields.fail(nmea::errc::out_of_range);
    said.mode = letter(fields);
    said.gnss_offset = scaled(fields);
    said.ocxo_offset = scaled(fields);
    said.ensemble_offset = scaled(fields);
    said.sigma = size(fields);
    return said;
  }

  static constexpr pvtrs status(nmea::field_reader& fields) noexcept {
    pvtrs said;
    said.mode = letter(fields);
    said.fix = number<std::uint8_t>(fields);
    said.satellites = number<std::uint8_t>(fields);
    said.receiver_resets = number<std::uint16_t>(fields);
    said.holdover_1h = size(fields);
    if (const auto celsius = fields.next(thousandths)) {
      if (*celsius < -1'000'000 || *celsius > 1'000'000)
        fields.fail(nmea::errc::out_of_range); // the formatter has the real limits
      said.ocxo_temperature_mc = static_cast<std::int32_t>(*celsius);
    }
    said.coarse = number<std::uint32_t>(fields);
    said.fine = number<std::uint32_t>(fields);
    for (const char digit : fields.raw()) // eight of them, or the line is not what it was
      said.alarms = said.alarms << 4 | (static_cast<unsigned>(detail::hex_value(digit)) & 0xf);
    return said;
  }

  static constexpr pvtrx pi_clock(nmea::field_reader& fields) noexcept {
    pvtrx said;
    clock(fields, said.time);
    said.count.cycles = number<std::uint64_t>(fields); // 18 digits: 300,000 years at 100 kHz
    const auto part = fields.need(fields.next(nmea::parse_decimal)).at_scale(6);
    if (!part || *part < 0 || *part > 999'999)
      fields.fail(nmea::errc::out_of_range);
    else
      said.count.fraction = static_cast<std::uint32_t>(
          ((static_cast<std::uint64_t>(*part) << 32) + 500'000) / 1'000'000);
    return said;
  }

  nmea::basic_framer<256> framer_; // the receiver's own sentences are longer than the board's
  line heard_;
  text_counters counters_;
};

} // namespace vtr::hatproto

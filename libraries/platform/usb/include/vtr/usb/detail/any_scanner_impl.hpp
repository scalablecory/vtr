// The bodies of any_scanner.hpp's typed_lines. Their declarations and contracts are in
// `../any_scanner.hpp`, which includes this file at its end.
#pragma once

#include <vtr/usb/any_scanner.hpp>

namespace vtr::usb {

namespace detail {

// Num Lock and Scroll Lock change nothing that is typed here. (Caps Lock does.)
constexpr bool types_nothing(std::uint8_t usage) noexcept {
  constexpr std::uint8_t scroll_lock = 0x47, num_lock = 0x53;
  return usage >= hid::usage_left_control || usage == scroll_lock || usage == num_lock;
}

// The character of a key, a number pad's too (HID Usage Tables 1.4, chapter 10: 54 to 63); 0 for
// one that has none, or is held together with Control, Alt or the like.
constexpr char character_of(std::uint8_t usage, std::uint8_t modifiers) noexcept {
  constexpr std::uint8_t shifts = 0x22, pad_first = 0x54, pad_last = 0x63;
  if ((modifiers & ~shifts) != 0)
    return 0;
  if (usage >= pad_first && usage <= pad_last)
    return "/*-+\n1234567890."[usage - pad_first];
  return hid::to_ascii(usage, modifiers);
}

} // namespace detail

template <class Keyboard, class T>
void typed_lines::take(part& of, socket /*at*/, Keyboard& from, T& timers) noexcept {
  const auto& seen = from.stats();
  const std::uint64_t faults =
      seen.bad_reports + seen.phantom + seen.read_errors + seen.events_dropped;
  if (faults != of.faults) { // a key may be missing: before this one, or before the next
    of.faults = faults;
    of.damaged = true;
  }
  std::array<char, 16> typed; // a report makes no more than 14 events
  std::size_t count = 0;
  while (const auto event = from.next())
    if (event->pressed && !detail::types_nothing(event->usage) && count < typed.size())
      typed[count++] = detail::character_of(event->usage, event->modifiers);
  if (count == 0)
    return;
  if (of.untouched) {
    of.untouched = false;
    if (timers.now() < of.settled)
      of.damaged = true;
  }
  for (const char c : std::span(typed).first(count)) {
    constexpr char escape = '\x1b';
    if (count > 1 || c == 0 || c == escape)
      of.damaged = true;
    if (c == '\n') {
      finish(of);
    } else if (c == '\b') {
      if (of.length != 0)
        --of.length;
    } else if (of.length == of.text.size()) {
      of.too_long = true;
    } else {
      of.text[of.length++] = c;
    }
  }
}

inline void typed_lines::finish(part& of) noexcept {
  const std::size_t length = of.length;
  if (of.damaged) {
    ++stats.damaged;
  } else if (of.too_long) {
    ++stats.too_long;
  } else if (length != 0 && length + 1 > room - count_) {
    ++stats.no_room;
  } else if (length != 0) {
    const auto put = [&](char c) noexcept { text_[(first_ + count_++) % room] = c; };
    for (std::size_t i = 0; i < length; ++i)
      put(of.text[i]);
    put('\n');
    ++stats.lines;
  }
  of.length = 0;
  of.damaged = of.too_long = false;
}

inline void typed_lines::gone(const part& of) noexcept {
  if (of.length != 0 || of.damaged || of.too_long)
    ++stats.damaged;
}

inline std::optional<std::string_view> typed_lines::next(std::span<char> into) noexcept {
  while (count_ != 0) {
    std::size_t length = 0;
    for (; text_[(first_ + length) % room] != '\n'; ++length)
      if (length < into.size())
        into[length] = text_[(first_ + length) % room];
    first_ = (first_ + length + 1) % room;
    count_ -= length + 1;
    if (length <= into.size())
      return std::string_view(into.data(), length);
    ++stats.too_long;
  }
  return std::nullopt;
}

} // namespace vtr::usb

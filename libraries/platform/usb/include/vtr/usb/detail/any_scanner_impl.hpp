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
  const std::uint64_t packets = seen.reports + seen.bad_reports + seen.phantom;
  if (faults != of.faults) { // a key may be missing: before this one, or before the next
    stats.faults += faults - of.faults;
    of.faults = faults;
    of.in_doubt = false;
    fault(of, timers.now());
  } else if (packets != of.packets) {
    of.in_doubt = false; // nothing was lost
  }
  of.packets = packets;
  if (const std::uint64_t more = seen.doubts - of.doubts; more != 0) {
    stats.doubts += more;
    of.doubts = seen.doubts;
    // After two of them the next packet's PID is the same whether both lost a report or neither.
    if (std::exchange(of.in_doubt, true) || more > 1) {
      ++stats.faults;
      fault(of, timers.now());
    }
  }
  std::array<char, 16> typed; // a report makes no more than 14 events
  std::size_t count = 0;
  while (const auto event = from.next())
    if (event->pressed && !detail::types_nothing(event->usage) && count < typed.size())
      typed[count++] = detail::character_of(event->usage, event->modifiers);
  if (count == 0)
    return;
  const time::instant now = timers.now();
  if (!of.typed && now - of.last >= patience) { // what was lost then is no part of this line
    if (of.linked()) {
      lose(of.why());
      intrusive_list<part>::erase(of);
    }
    of.damaged = false;
  }
  if (of.untouched) {
    of.untouched = false;
    if (now < of.settled)
      of.damaged = true;
  }
  of.last = now;
  for (const char c : std::span(typed).first(count))
    type(of, c, count == 1);
}

// A fault while nothing of a line has come may have taken the release of the last Enter. One that
// follows soon after it has taken more. What is to be told already is not put off by one more: a
// scanner may fail at every read.
inline void typed_lines::fault(part& of, time::instant now) noexcept {
  const time::instant was_due = of.due;
  if (of.told) {
    of.due = now + patience;
  } else if (!of.begun) {
    of.begun = of.damaged && now - of.last < settle;
    of.due = of.last + settle;
  } else if (!of.lost()) {
    of.due = now + settle;
  }
  of.damaged = true;
  of.clean = false;
  of.last = now;
  went_on(of, was_due);
}

// `clear` when its place among the others is known.
inline void typed_lines::type(part& of, char c, bool clear) noexcept {
  constexpr char escape = '\x1b';
  const time::instant was_due = of.due;
  if (!clear || c == 0 || c == escape) {
    of.damaged = true;
    of.clean = false;
  }
  if (c == '\n') {
    finish(of);
    return;
  }
  if (c == '\b') {
    if (of.length != 0)
      --of.length;
    if (of.length < of.refused)
      of.clean = false; // that line goes on
  } else if (of.length == of.text.size()) {
    of.too_long = true;
  } else {
    of.text[of.length++] = c;
  }
  of.begun = of.typed = of.fresh = of.length != 0 || of.lost();
  of.due = of.last + (of.lost() ? settle : patience);
  went_on(of, was_due);
}

// Whoever waits has to look again only if it is due sooner than it was.
inline void typed_lines::went_on(part& of, time::instant was_due) noexcept {
  of.told = false;
  if (of.begun != of.linked()) {
    if (of.begun)
      open_.push_back(of);
    else
      intrusive_list<part>::erase(of);
    news_ = true;
  }
  news_ = news_ || of.due < was_due;
}

inline void typed_lines::finish(part& of) noexcept {
  std::size_t length = of.length;
  if (of.again()) { // the second reading is whole, and agrees with the first
    length = of.refused;
    of.damaged = false;
  }
  if (of.lost()) {
    if (!of.told)
      lose(of.damaged ? line_loss::damaged : line_loss::too_long);
  } else if (length != 0 && count_ + length + 1 > room) {
    lose(line_loss::no_room);
  } else if (length != 0) {
    for (std::size_t i = 0; i < length; ++i)
      put(of.text[i]);
    put('\n');
    ++stats.lines;
  }
  of.length = of.refused = 0;
  of.damaged = of.too_long = of.begun = of.typed = of.fresh = false;
  went_on(of, of.due);
}

// Without a place it is told with the one before it: only a loss takes the last place.
inline void typed_lines::lose(line_loss why) noexcept {
  ++(why == line_loss::too_long     ? stats.too_long
     : why == line_loss::damaged    ? stats.damaged
     : why == line_loss::unfinished ? stats.unfinished
     : why == line_loss::missed     ? stats.missed
                                    : stats.no_room);
  if (count_ != places)
    put(static_cast<char>(why));
}

inline void typed_lines::gone(const part& of) noexcept {
  if (of.begun && !of.told)
    lose(of.fresh ? line_loss::damaged : line_loss::missed);
}

inline time::instant typed_lines::due() noexcept {
  time::instant first = time::instant::max();
  open_.for_each([&](const part& of) {
    if (of.due < first)
      first = of.due;
  });
  return first;
}

inline void typed_lines::look(time::instant now) noexcept {
  news_ = false;
  for (;;) {
    part* late = nullptr;
    open_.for_each([&](part& of) {
      if (of.due <= now)
        late = &of;
    });
    if (late == nullptr)
      return;
    lose(late->why());
    // One without its Enter may go on, and lost nothing that its number would show.
    late->refused = late->damaged ? late->length : std::uint8_t{0};
    late->clean = true;
    late->damaged = late->told = true; // what still comes is the rest of it
    late->fresh = false;
    intrusive_list<part>::erase(*late);
  }
}

inline std::optional<scanned_line> typed_lines::next(std::span<char> into) noexcept {
  if (count_ == 0)
    return std::nullopt;
  constexpr char last_loss = static_cast<char>(line_loss::missed);
  if (const char lost = text_[first_]; lost > 0 && lost <= last_loss) { // no key types these
    first_ = (first_ + 1) % places;
    --count_;
    return scanned_line(static_cast<line_loss>(lost));
  }
  std::size_t length = 0;
  for (; text_[(first_ + length) % places] != '\n'; ++length)
    if (length < into.size())
      into[length] = text_[(first_ + length) % places];
  first_ = (first_ + length + 1) % places;
  count_ -= length + 1;
  if (length <= into.size())
    return scanned_line(std::string_view(into.data(), length));
  ++stats.too_long;
  return scanned_line(line_loss::too_long);
}

} // namespace vtr::usb

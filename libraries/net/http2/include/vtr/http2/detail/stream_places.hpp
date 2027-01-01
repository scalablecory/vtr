// Which of a row of slots a stream is in, and which one is free, without a look at each: a table of
// 64 entries by the stream's ID, and the slots of one entry in a chain. The streams that one side
// opens have every second ID, so up to 64 that follow each other have an entry each. A client that
// picks its IDs so that they share one makes its own connection look at each slot, as a plain
// search does. For connection's table of streams and for the server's slots.
//
// A slot is any struct with the members `id` (a std::uint32_t, zero in a free one) and `next` (a
// std::uint16_t, this table's own). Whoever sets an `id` or empties a slot says so here.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace vtr::http2::detail {

class stream_places {
public:
  // Places are counted from 1 in 16 bits.
  static constexpr std::size_t most = 65534;

  // The slot of stream `id`; null when none has it.
  template <class Slot>
  [[nodiscard]] Slot* find(Slot* slots, std::uint32_t id) const noexcept {
    for (std::uint16_t place = first_[entry(id)]; place != 0;) {
      Slot& s = slots[place - 1];
      if (s.id == id)
        return &s;
      place = s.next;
    }
    return nullptr;
  }
  // `s`, a free slot, has the stream `id` from here on.
  template <class Slot>
  void take(Slot* slots, Slot& s, std::uint32_t id) noexcept {
    std::uint16_t& first = first_[entry(id)];
    s.id = id;
    s.next = first;
    first = static_cast<std::uint16_t>(&s - slots + 1);
    ++taken_;
  }
  // `s` is about to be emptied. Nothing when it is free.
  template <class Slot>
  void leave(Slot* slots, Slot& s) noexcept {
    if (s.id == 0)
      return;
    const auto place = static_cast<std::uint16_t>(&s - slots + 1);
    std::uint16_t* at = &first_[entry(s.id)];
    while (*at != place)
      at = &slots[*at - 1].next;
    *at = s.next;
    --taken_;
    full_ = std::min<std::uint16_t>(full_, static_cast<std::uint16_t>(place - 1));
  }
  // The first free one of the first `used` slots, counted from 0; `used` when each has a stream.
  template <class Slot>
  [[nodiscard]] std::size_t first_free(const Slot* slots, std::size_t used) noexcept {
    while (full_ < used && slots[full_].id != 0)
      ++full_;
    return full_;
  }
  // How many slots have a stream.
  [[nodiscard]] std::uint32_t taken() const noexcept { return taken_; }

private:
  static constexpr std::size_t entry(std::uint32_t id) noexcept { return (id >> 1) % 64; }

  std::array<std::uint16_t, 64> first_{}; // places; 0: none
  std::uint16_t taken_ = 0;
  std::uint16_t full_ = 0; // each of the first `full_` slots has a stream
};

} // namespace vtr::http2::detail

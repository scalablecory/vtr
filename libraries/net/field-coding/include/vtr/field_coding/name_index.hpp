// An index of a static table by the length of its names, made at compile time, so that an
// encoder looks at the few entries that can match and not at the whole table: HPACK's 61
// (RFC 7541 Appendix A) and QPACK's 99 (RFC 9204 Appendix A).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace vtr::field_coding {

// `Count` entries, names of at most `Longest` octets. One octet for each entry and for each
// length.
template <std::size_t Count, std::size_t Longest>
struct name_index {
  static_assert(Count <= 255, "an entry's place is kept in one octet");
  std::array<std::uint8_t, Count> entries{};     // by name length, equal lengths in table order
  std::array<std::uint8_t, Longest + 2> first{}; // of each length, the first in `entries`

  // The places in the table, ascending, of the entries whose names have `length` octets.
  [[nodiscard]] constexpr std::span<const std::uint8_t> of(std::size_t length) const noexcept {
    if (length > Longest)
      return {};
    return {entries.data() + first[length], entries.data() + first[length + 1]};
  }
};

// The longest name in `table`, whose entries have a `name`.
template <class Entry, std::size_t Count>
consteval std::size_t longest_name(const Entry (&table)[Count]) noexcept {
  std::size_t longest = 0;
  for (const Entry& e : table)
    longest = e.name.size() > longest ? e.name.size() : longest;
  return longest;
}

// The index of `table`; `Longest` is longest_name(table).
template <std::size_t Longest, class Entry, std::size_t Count>
consteval name_index<Count, Longest> index_names(const Entry (&table)[Count]) noexcept {
  name_index<Count, Longest> index;
  std::size_t at = 0;
  for (std::size_t length = 0; length <= Longest; ++length) {
    index.first[length] = static_cast<std::uint8_t>(at);
    for (std::size_t i = 0; i < Count; ++i)
      if (table[i].name.size() == length)
        index.entries[at++] = static_cast<std::uint8_t>(i);
  }
  index.first[Longest + 1] = static_cast<std::uint8_t>(at);
  return index;
}

} // namespace vtr::field_coding

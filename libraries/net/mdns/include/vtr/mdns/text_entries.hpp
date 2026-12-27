// What a service says about itself, by name: the entries of a TXT record's data, as DNS-SD writes
// them (RFC 6763 6.3 to 6.5): "ty=LaserWriter", "rp=ipp/print".
//
//   if (const auto model = mdns::entry_of(text, "ty"))
//     show(model->value);
//
// A stranger wrote the data, and anything may be in it: what is no entry is passed over, a string
// that ends after the data is read as far as it goes. shown_text.hpp makes a value fit to show.
#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

namespace vtr::mdns {

// One entry, a view of the data. One without a '=' has no value: that it is there says all (6.4).
struct text_entry {
  std::string_view key;   // one printable ASCII character at least, and no '='
  std::string_view value; // any bytes
  bool has_value = false;
};

namespace detail {
// The entry that a string holds; nothing for one without a key, and for a key that is no key.
constexpr std::optional<text_entry> read_entry(std::string_view text) noexcept {
  const std::size_t end = text.find('=');
  const bool has_value = end != std::string_view::npos;
  const std::string_view key = text.substr(0, end);
  if (key.empty())
    return std::nullopt;
  for (const char c : key)
    if (c < 0x20 || c > 0x7e)
      return std::nullopt;
  return text_entry{key, has_value ? text.substr(end + 1) : std::string_view(), has_value};
}
// Upper and lower case are the same in a key.
constexpr bool same_key(std::string_view a, std::string_view b) noexcept {
  const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (lower(a[i]) != lower(b[i]))
      return false;
  return true;
}
} // namespace detail

// Calls `visit(std::string_view)` for each of the strings that TXT data is made of, until it
// returns false.
template <class Visit>
constexpr void each_string(std::string_view text, Visit visit) {
  while (!text.empty()) {
    const std::string_view next = text.substr(1, static_cast<unsigned char>(text[0]));
    if (!visit(next))
      return;
    text.remove_prefix(1 + next.size());
  }
}

// The entry with this key, in upper or lower case. Of two the first counts (6.4).
constexpr std::optional<text_entry> entry_of(std::string_view text, std::string_view key) noexcept {
  std::optional<text_entry> found;
  each_string(text, [&](std::string_view each) {
    const auto entry = detail::read_entry(each);
    if (entry && detail::same_key(entry->key, key))
      found = entry;
    return !found;
  });
  return found;
}

// Calls `visit(const text_entry&)` for each entry, in the order in which they stand, without
// those whose key was there before. The time grows with the square of their number.
template <class Visit>
constexpr void each_entry(std::string_view text, Visit visit) {
  each_string(text, [&](std::string_view each) {
    if (const auto entry = detail::read_entry(each))
      if (entry_of(text, entry->key)->key.data() == entry->key.data())
        visit(*entry);
    return true;
  });
}

} // namespace vtr::mdns

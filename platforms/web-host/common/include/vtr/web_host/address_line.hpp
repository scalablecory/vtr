// The event log's mDNS address line fitted to the console (request_line.hpp has the
// widths): after each change of the addresses the responder advertises, "vtr.local
// advertises A, B (C added)", every address it holds now in its order (A first, then AAAA),
// then what changed ("C added", "D lost", "C added, D lost"). The addresses gained and lost
// are fitted first and the set gets the columns left; a list
// that does not fit shows its first addresses and "and N more", or "N addresses" when not
// even one fits. The texts also fit the record's text area (log::text_capacity, shared with
// the hostname): an address is ASCII, one column a byte, and the line's columns are fewer
// than the area's bytes, so only a hostname too long for the line cuts them.
// event_log.hpp's host_events writes the line.
#pragma once

#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/io/address.hpp>
#include <vtr/log/record.hpp>
#include <vtr/web_host/request_line.hpp>

namespace vtr::web_host {

// A list of addresses as the line shows it: the IPv4 one (unspecified: none), then the
// IPv6 ones in order. The span is borrowed.
struct address_texts_of {
  io::ipv4_address v4{};
  std::span<const io::ipv6_address> v6{};
};

// How many addresses `list` holds.
[[nodiscard]] inline std::size_t address_count(const address_texts_of& list) noexcept {
  return (list.v4.is_any() ? 0 : 1) + list.v6.size();
}

// The columns of `text`'s literal parts: a message template's, its fields left out.
[[nodiscard]] constexpr std::size_t literal_columns(std::string_view text) noexcept {
  std::size_t columns = 0;
  bool in_field = false;
  for (const char c : text) {
    if (c == '{')
      in_field = true;
    else if (c == '}')
      in_field = false;
    else if (!in_field)
      ++columns;
  }
  return columns;
}

// One list fitted to a number of columns (the header comment), copied into this object.
class fitted_addresses {
public:
  static constexpr std::size_t max_addresses = 8; // more are counted in "and N more"

  // `empty`: the text for a list with no address.
  fitted_addresses(const address_texts_of& list, std::size_t columns,
                   std::string_view empty) noexcept;
  fitted_addresses(const fitted_addresses&) = delete;
  fitted_addresses& operator=(const fitted_addresses&) = delete;

  [[nodiscard]] std::string_view view() const noexcept { return {buf_, size_}; }
  // The columns of the shortest form ("no address", "N addresses"): what a line reserves for
  // a list it fits after another.
  [[nodiscard]] static std::size_t least_columns(const address_texts_of& list,
                                                 std::string_view empty) noexcept;

private:
  void append(std::string_view text) noexcept {
    for (const char c : text)
      if (size_ < sizeof buf_)
        buf_[size_++] = c;
  }
  void append_count(std::size_t count) noexcept;
  // The whole count, as "N addresses" or "1 address".
  void append_total(std::size_t n) noexcept {
    append_count(n);
    append(n == 1 ? one : many);
  }
  static constexpr std::size_t digits(std::size_t n) noexcept {
    std::size_t k = 1;
    for (; n >= 10; n /= 10)
      ++k;
    return k;
  }
  static constexpr std::string_view and_more = " and ", more = " more";
  static constexpr std::string_view one = " address", many = " addresses";

  char buf_[log::text_capacity]{};
  std::size_t size_ = 0;
};

// The two texts of an address line: the set now, and the change (the addresses gained and
// lost, each list fitted, with their words), as the header comment says. `fixed`: the
// template's literal columns; at least one of `added` and `lost` holds an address.
class address_line {
public:
  address_line(std::string_view hostname, std::size_t fixed, const address_texts_of& now,
               const address_texts_of& added, const address_texts_of& lost) noexcept;
  address_line(const address_line&) = delete;
  address_line& operator=(const address_line&) = delete;

  [[nodiscard]] std::string_view now() const noexcept { return now_.view(); }
  [[nodiscard]] std::string_view change() const noexcept { return {change_, change_size_}; }

private:
  // Each fitted with the columns left after the lists fitted before it.
  struct budget {
    std::size_t left;
    [[nodiscard]] std::size_t less(std::size_t used) const noexcept {
      return used < left ? left - used : 0;
    }
  };
  static constexpr std::string_view no_address = "no address";
  static constexpr std::string_view added_word = " added", lost_word = " lost", comma = ", ";
  // The columns of the change's words for these lists.
  static std::size_t word_columns(const address_texts_of& added,
                                  const address_texts_of& lost) noexcept {
    const bool gained = address_count(added) != 0, went = address_count(lost) != 0;
    return (gained ? added_word.size() : 0) + (went ? lost_word.size() : 0) +
           (gained && went ? comma.size() : 0);
  }
  void append_change(std::string_view text) noexcept {
    for (const char c : text)
      if (change_size_ < sizeof change_)
        change_[change_size_++] = c;
  }

  budget all_;
  fitted_addresses lost_, added_, now_;
  char change_[log::text_capacity]{};
  std::size_t change_size_ = 0;
};

inline void fitted_addresses::append_count(std::size_t count) noexcept {
  char text[20];
  std::size_t k = 0;
  do {
    text[k++] = static_cast<char>('0' + count % 10);
    count /= 10;
  } while (count != 0);
  while (k > 0)
    append(std::string_view(&text[--k], 1));
}

inline std::size_t fitted_addresses::least_columns(const address_texts_of& list,
                                                   std::string_view empty) noexcept {
  const std::size_t n = address_count(list);
  if (n == 0)
    return empty.size();
  return digits(n) + (n == 1 ? one : many).size();
}

inline fitted_addresses::fitted_addresses(const address_texts_of& list, std::size_t columns,
                                          std::string_view empty) noexcept {
  const std::size_t total = address_count(list);
  if (total == 0) {
    append(empty);
    return;
  }
  // Each address's text, in the list's order.
  char texts[max_addresses][46];
  std::size_t sizes[max_addresses]{};
  std::size_t known = 0;
  if (!list.v4.is_any())
    sizes[known++] = io::format(list.v4, texts[0]);
  for (std::size_t i = 0; i < list.v6.size() && known < max_addresses; ++i, ++known)
    sizes[known] = io::format(list.v6[i], texts[known]);
  // The most addresses that fit, with "and N more" after them when some are left out.
  std::size_t shown = 0;
  for (std::size_t k = known; k >= 1; --k) {
    std::size_t width = 2 * (k - 1); // ", " between
    for (std::size_t i = 0; i < k; ++i)
      width += sizes[i];
    if (k < total)
      width += and_more.size() + digits(total - k) + more.size();
    if (width <= columns) {
      shown = k;
      break;
    }
  }
  if (shown == 0) {
    append_total(total);
    return;
  }
  for (std::size_t i = 0; i < shown; ++i) {
    if (i > 0)
      append(", ");
    append(std::string_view(texts[i], sizes[i]));
  }
  if (shown < total) {
    append(and_more);
    append_count(total - shown);
    append(more);
  }
}

inline address_line::address_line(std::string_view hostname, std::size_t fixed,
                                  const address_texts_of& now, const address_texts_of& added,
                                  const address_texts_of& lost) noexcept
    : all_{budget{message_columns}.less(escaped_columns(hostname) + fixed +
                                        word_columns(added, lost))},
      lost_(lost,
            all_.less(fitted_addresses::least_columns(now, no_address) +
                      fitted_addresses::least_columns(added, {})),
            {}),
      added_(added,
             all_.less(fitted_addresses::least_columns(now, no_address) + lost_.view().size()), {}),
      now_(now, all_.less(lost_.view().size() + added_.view().size()), no_address) {
  if (address_count(added) != 0) {
    append_change(added_.view());
    append_change(added_word);
  }
  if (address_count(added) != 0 && address_count(lost) != 0)
    append_change(comma);
  if (address_count(lost) != 0) {
    append_change(lost_.view());
    append_change(lost_word);
  }
}

} // namespace vtr::web_host

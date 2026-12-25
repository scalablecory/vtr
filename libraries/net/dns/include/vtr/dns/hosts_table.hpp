// A hosts file's text that is asked for many names: the answers of find_in_hosts (hosts.hpp),
// from a long text as fast as from a short one.
//
//   dns::hosts_table table(std::move(text), key);
//   while (!table.ready()) {
//     table.step();                 // some ten microseconds
//     co_await loop.yield();
//   }
//   const dns::result found = table.find("printer", dns::family::ipv4);
//
// A text of `searched_whole` bytes at most is ready at once and has no memory but its own: find
// reads it through, as find_in_hosts does. Blocking lists have a hundred thousand lines, which
// would keep a core for milliseconds at each lookup. For those the steps make a hash table of
// where each name stands, two places of 8 bytes for each name: 1.6 MiB for 100,000 names, in
// pieces of 4 KiB, so that no step is long.
//
// The text is untrusted. The hash is keyed, so that nobody can write names that all fall on one
// place, and a name has at most 2 * max_addresses places, on however many lines it is.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/dns/hosts.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/random/siphash.hpp>

namespace vtr::dns {

namespace detail {

// Goes through a hosts file's names, any number of bytes at a time.
class hosts_scan {
public:
  static constexpr std::size_t max_word = 255; // a longer one is no name, and no address
  struct found_name {
    std::uint32_t name = 0, address = 0; // where in the text each begins
  };

  // The next name of a line with an address, if one begins before `limit`; false at the limit.
  bool next(std::string_view text, std::size_t limit, found_name& out) noexcept {
    while (at_ < limit) {
      const char c = text[at_];
      if (c == '\n') {
        in_ = part::address;
        ++at_;
      } else if (in_ == part::rest || c == '#') {
        in_ = part::rest; // to the end of the line, or as much of it as there is to go
        at_ = std::min(text.substr(0, limit).find('\n', at_), limit);
      } else if (is_blank(c)) {
        if (in_ == part::long_word)
          in_ = part::names;
        ++at_;
      } else if (in_ == part::long_word) {
        ++at_;
      } else if (take(text, out)) {
        return true;
      }
    }
    return false;
  }
  [[nodiscard]] std::size_t at() const noexcept { return at_; }

private:
  // What stands at `at_`.
  enum class part : std::uint8_t {
    address,   // the line's first word, or blanks before it
    names,     // a name, or blanks
    long_word, // the rest of a word that is no name
    rest,      // a comment, or a line without an address
  };
  static constexpr bool is_blank(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v';
  }

  // Goes past the word at `at_`; true for a name.
  bool take(std::string_view text, found_name& out) noexcept {
    const std::string_view rest = text.substr(at_, max_word + 1);
    const std::string_view word = rest.substr(0, rest.find_first_of(" \t\r\f\v#\n"));
    const std::size_t begin = at_;
    at_ += word.size();
    if (in_ == part::address) {
      const bool known = io::parse_ipv4(word) || io::parse_ipv6(word);
      in_ = known ? part::names : part::rest;
      address_ = static_cast<std::uint32_t>(begin);
      return false;
    }
    if (word.size() > max_word) {
      in_ = part::long_word;
      return false;
    }
    out = {static_cast<std::uint32_t>(begin), address_};
    return true;
  }

  std::size_t at_ = 0;
  std::uint32_t address_ = 0; // of the line at `at_`, once it is past it
  part in_ = part::address;
};

} // namespace detail

// The text, and for a long one its table. It moves; what `find` gives does not depend on it.
class hosts_table {
public:
  static constexpr std::size_t searched_whole = 4096;
  static constexpr std::size_t step_bytes = 16 * 1024; // of the text, that a step reads
  static constexpr std::size_t names_a_step = 256;     // that a step puts into the table

  // No names.
  hosts_table() noexcept = default;
  // `secret` is of no other use than to this hash, or to other ones. A text has less than 2 GiB
  // (asserted).
  hosts_table(std::string text, const random::key& secret) noexcept
      : text_(std::move(text)), secret_(secret),
        doing_(text_.size() <= searched_whole ? stage::ready : stage::counting) {
    VTR_ASSERT(text_.size() < std::size_t{1} << 31);
  }

  // Whether `find` may be asked.
  [[nodiscard]] bool ready() const noexcept { return doing_ == stage::ready; }

  // A part of the work until it is ready. Throws: std::bad_alloc, after which the same step may
  // be tried again.
  void step() {
    detail::hosts_scan::found_name one;
    const std::size_t limit = std::min(scan_.at() + step_bytes, text_.size());
    switch (doing_) {
    case stage::counting:
      while (scan_.next(text_, limit, one))
        ++names_;
      if (scan_.at() < text_.size())
        return;
      pieces_.reserve(pieces_wanted());
      scan_ = {};
      doing_ = names_ == 0 ? stage::ready : stage::making;
      return;
    case stage::making:
      for (std::size_t i = 0; i < pieces_a_step && pieces_.size() < pieces_wanted(); ++i)
        pieces_.emplace_back(piece_size);
      if (pieces_.size() == pieces_wanted())
        doing_ = stage::filling;
      return;
    case stage::filling:
      for (std::size_t i = 0; i < names_a_step && scan_.next(text_, limit, one); ++i)
        put(one);
      if (scan_.at() >= text_.size())
        doing_ = stage::ready;
      return;
    case stage::ready:
      return;
    }
  }

  // What find_in_hosts says of the text. A name over 255 bytes is not found in a long one.
  [[nodiscard]] result find(std::string_view name, family kind) const noexcept {
    VTR_ASSERT(ready());
    if (text_.size() <= searched_whole)
      return find_in_hosts(text_, name, kind);
    result out;
    out.type = record_type(kind);
    out.code = status::no_such_name;
    name = detail::without_root(name);
    if (names_ == 0 || name.empty() || name.size() > detail::hosts_scan::max_word)
      return out;
    for (std::size_t i = place_of(name); at(i).name != 0; i = after(i)) {
      if (!is(at(i), name))
        continue;
      out.code = status::no_data;
      detail::add_address(word_at(at(i).address), kind, out);
    }
    if (out.count != 0)
      out.code = status::ok;
    return out;
  }

private:
  using slot = detail::hosts_scan::found_name; // empty: name 0, where only an address can stand
  static constexpr std::size_t piece_size = 4096 / sizeof(slot);
  static constexpr std::size_t pieces_a_step = 4;
  enum class stage : std::uint8_t { counting, making, filling, ready };

  [[nodiscard]] std::size_t pieces_wanted() const noexcept {
    return (2 * names_ + piece_size - 1) / piece_size;
  }
  [[nodiscard]] const slot& at(std::size_t i) const noexcept {
    return pieces_[i / piece_size][i % piece_size];
  }
  [[nodiscard]] std::size_t places() const noexcept { return pieces_.size() * piece_size; }
  [[nodiscard]] std::size_t after(std::size_t i) const noexcept {
    return i + 1 == places() ? 0 : i + 1;
  }
  [[nodiscard]] std::string_view word_at(std::uint32_t where) const noexcept {
    std::string_view rest = std::string_view(text_).substr(where, detail::hosts_scan::max_word + 1);
    rest = rest.substr(0, rest.find('\n'));
    return detail::take_word(rest);
  }
  [[nodiscard]] bool is(const slot& one, std::string_view name) const noexcept {
    return detail::same_letters(detail::without_root(word_at(one.name)), name);
  }
  // Where the places of `name` begin: in any capitals, without the dot at its end.
  [[nodiscard]] std::size_t place_of(std::string_view name) const noexcept {
    std::array<std::byte, detail::hosts_scan::max_word> small;
    std::ranges::transform(name, small.begin(),
                           [](char c) { return static_cast<std::byte>(detail::lower(c)); });
    const std::uint64_t hash = random::siphash13(secret_, std::span(small).first(name.size()));
    return static_cast<std::size_t>(((hash >> 32) * places()) >> 32);
  }

  // Behind the name's other places, so that its addresses stay in their order. Not one that it
  // has, nor more of a family than an answer holds.
  void put(const slot& one) noexcept {
    const std::string_view name = detail::without_root(word_at(one.name));
    if (name.empty())
      return;
    const std::string_view address = word_at(one.address);
    const family kind = io::parse_ipv4(address) ? family::ipv4 : family::ipv6;
    result known;
    std::size_t i = place_of(name);
    for (; at(i).name != 0; i = after(i))
      if (is(at(i), name))
        detail::add_address(word_at(at(i).address), kind, known);
    const auto before = known.count;
    detail::add_address(address, kind, known);
    if (known.count != before)
      pieces_[i / piece_size][i % piece_size] = one;
  }

  std::string text_;
  random::key secret_{0, 0};
  std::vector<std::vector<slot>> pieces_; // at least half of the places are empty
  std::size_t names_ = 0;                 // of the text, counted
  detail::hosts_scan scan_;               // how far this pass is
  stage doing_ = stage::ready;
};

// known_here (hosts.hpp) with a table in place of the text.
inline std::optional<result> known_here(std::string_view name, family kind,
                                        const hosts_table& hosts, time::instant now) noexcept {
  return detail::known_with(name, kind, now, [&] { return hosts.find(name, kind); });
}

} // namespace vtr::dns

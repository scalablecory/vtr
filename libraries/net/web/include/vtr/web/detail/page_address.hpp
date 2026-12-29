// Follows the address in an attribute of a piece of HTML (page_piece.hpp), character by
// character while the program is compiled, to say where a word may be put into it: behind the
// site and the scheme, so that no word can choose either.
//
// The states are those of the URL standard's parser (WHATWG, 4.4), as far as they matter here.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace vtr::web::detail {

// One address, read from its first character.
class page_address {
public:
  // What stood between two '/'.
  enum class segment : std::uint8_t {
    without_value, // or with one beside a character that makes it an ordinary name
    whole,         // one value and nothing else
    could_be_dots, // values and dots alone, which together may be a `..`
  };
  struct ended_segment {
    segment is = segment::without_value;
    std::size_t part = 0; // the last value in it: which, and where it is in the piece
    std::size_t from = 0, to = 0;
  };

  // Takes a character that the program wrote.
  constexpr void take(char c) noexcept {
    const auto byte = static_cast<unsigned char>(c);
    // A browser drops line ends, takes '\' for a '/', and reads `&...;` first. Behind the '?'
    // an '&' is the usual thing.
    if (byte <= 0x20 || c == '\\' || (c == '&' && at_ != place::query && at_ != place::fragment))
      odd_ = true;
    // Behind an empty value, "//" would begin a site; a %40 would be a second '@'; and a number
    // has no other part.
    if ((is_mailbox() && (c == '/' || c == '#' || c == '%')) ||
        (is_phone() && (c == '/' || c == '#' || c == '?' || c == '%')))
      odd_ = true;
    const bool dot = c == '.' || dot_escape(c);
    if (at_ == place::path || at_ == place::slash) {
      if (c != '/' && c != '?' && c != '#') {
        only_values_ = false;
        only_dots_ = only_dots_ && dot;
      }
    }
    at_ = behind(c);
  }

  // Whether a word may stand here.
  [[nodiscard]] constexpr bool takes_a_word() const noexcept {
    return at_ == place::slash || at_ == place::path || at_ == place::query ||
           at_ == place::fragment || is_mailbox() || is_phone();
  }
  // Whether that word is whom a letter goes to, or a number to call.
  [[nodiscard]] constexpr bool is_mailbox() const noexcept { return at_ == place::mail; }
  [[nodiscard]] constexpr bool is_phone() const noexcept { return at_ == place::phone; }
  // A word stands here: the piece's value `part`, at [from, to) in it.
  constexpr void word(std::size_t part, std::size_t from, std::size_t to) noexcept {
    if (escape_ != 0) // it would end the program's own %..
      odd_ = true;
    if (at_ == place::slash)
      at_ = place::path;
    if (at_ != place::path)
      return;
    ++values_;
    last_.part = part;
    last_.from = from;
    last_.to = to;
  }

  // Whether `c` ends what stands between two '/'.
  [[nodiscard]] constexpr bool ends_segment(char c) const noexcept {
    return at_ == place::path && (c == '/' || c == '?' || c == '#');
  }
  // What it was; call it at `ends_segment` and at the end of the address.
  constexpr ended_segment end_segment() noexcept {
    ended_segment done = last_;
    if (values_ == 1 && only_values_)
      done.is = segment::whole;
    else if (values_ != 0 && only_dots_)
      done.is = segment::could_be_dots;
    last_ = {};
    values_ = 0;
    only_values_ = only_dots_ = true;
    return done;
  }

  // Whether the program's own part has what a browser reads as something else.
  [[nodiscard]] constexpr bool is_odd() const noexcept { return odd_; }

private:
  enum class place : std::uint8_t {
    start,
    name,         // a scheme, or the first name of a relative path: a ':' tells
    behind_colon, // of http: or https:, which "//" follows
    colon_slash,
    slash, // the first '/' of an address without a scheme
    host_start,
    host,
    path,
    query,
    fragment,
    mail,   // behind mailto:, before its '?'
    phone,  // behind tel:
    closed, // no word may follow: another scheme, or no site after "//"
  };

  [[nodiscard]] constexpr place behind(char c) noexcept {
    switch (at_) {
    case place::start:
      if (c == '/')
        return place::slash;
      [[fallthrough]];
    case place::name:
      if (c == ':')
        return behind_scheme();
      if (name_size_ < sizeof name_)
        name_[name_size_] = c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
      ++name_size_;
      return behind_site(c, place::name);
    case place::behind_colon:
      return c == '/' ? place::colon_slash : place::closed;
    case place::colon_slash:
      return c == '/' ? place::host_start : place::closed;
    case place::slash:
      return c == '/' ? place::host_start : behind_site(c, place::path);
    case place::host_start:
      return c == '/' || c == '?' || c == '#' ? place::closed : place::host;
    case place::host:
    case place::path:
      return behind_site(c, at_);
    case place::mail:
      return c == '?' ? place::query : place::mail;
    case place::query:
      return c == '#' ? place::fragment : place::query;
    case place::phone:
    case place::fragment:
    case place::closed:
      break;
    }
    return at_;
  }
  static constexpr place behind_site(char c, place otherwise) noexcept {
    return c == '/'   ? place::path
           : c == '?' ? place::query
           : c == '#' ? place::fragment
                      : otherwise;
  }
  [[nodiscard]] constexpr place behind_scheme() const noexcept {
    const std::string_view name{name_, name_size_ < sizeof name_ ? name_size_ : sizeof name_};
    if (name_size_ == name.size() && (name == "http" || name == "https"))
      return place::behind_colon;
    return name_size_ != name.size() ? place::closed
           : name == "mailto"        ? place::mail
           : name == "tel"           ? place::phone
                                     : place::closed;
  }
  // Whether `c` belongs to a `%2e`, which is a dot to a browser. `%2` alone is none.
  constexpr bool dot_escape(char c) noexcept {
    const std::uint8_t before = escape_;
    escape_ = c == '%' ? 1 : before == 1 ? 2 : 0;
    second_is_2_ = before == 1 ? c == '2' : second_is_2_;
    return c == '%' || (before == 1 && c == '2') ||
           (before == 2 && second_is_2_ && (c == 'e' || c == 'E'));
  }

  place at_ = place::start;
  bool odd_ = false;
  char name_[7]{}; // before the first ':', in small letters
  std::size_t name_size_ = 0;
  std::uint8_t escape_ = 0; // characters of a %.. so far
  bool second_is_2_ = false;
  // Of what stands behind the last '/':
  std::size_t values_ = 0;
  bool only_values_ = true; // no character of the program's
  bool only_dots_ = true;   // each of these is a dot
  ended_segment last_{};
};

} // namespace vtr::web::detail

// Message templates and fields (decision 0108 item 20). A message is a template argument,
// `"lease {addr} for {lease_s}s"`: each `{name}` is a field, `{{` and `}}` are literal
// braces. The template is parsed at compile time into a static `site`, so a malformed
// one (an unclosed or empty placeholder, a stray `}`, a name that is not [A-Za-z0-9_]+, a
// name used twice, more than `max_fields` placeholders) does not compile, and the logger
// checks that a call passes one argument per placeholder.
//
// Field types a call may pass, and what each is stored as: any signed integer of up to 64 bits
// (`signed_int`), such unsigned integer (`unsigned_int`), `bool`, `float` or `double` (`real`),
// `time::duration`, `io::ipv4_address`, `io::ipv6_address`, and text (`std::string_view`,
// `const char*`, a string literal). Text is copied into the record, truncated at a UTF-8 character
// boundary once the record's `text_capacity` is used up, and flagged; a null `const char*` is empty
// text. Any other type does not compile.
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <vtr/io/address.hpp>
#include <vtr/log/record.hpp>
#include <vtr/time/time.hpp>

namespace vtr::log {

// A message template as a template argument: the characters of a string literal.
template <std::size_t N>
struct message_text {
  char chars[N] = {};

  // NOLINTNEXTLINE(google-explicit-constructor): a literal converts, as a template argument
  consteval message_text(const char (&s)[N]) noexcept {
    for (std::size_t i = 0; i < N; ++i)
      chars[i] = s[i];
  }
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {chars, N - 1}; }
};

namespace detail {

// Called only from a constant evaluation of a malformed template: not constexpr, so the
// evaluation fails and the compiler shows this function's name and the argument.
void malformed_message_template(const char* why) noexcept;

constexpr bool name_char(char c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

// Parses `text` into `out`'s text, field count and names (the header comment has the
// grammar); `out`'s level and category are the caller's. Usable at run time too (the
// tests and the fuzz target call it). Returns false, with `*why` set and `out` partly
// filled, when the template is malformed.
constexpr bool parse_template(std::string_view text, site& out, const char** why) noexcept {
  out.text = text;
  out.field_count = 0;
  if (text.size() > 0xffff) {
    *why = "a template is at most 65535 bytes";
    return false;
  }
  std::size_t pos = 0;
  while (pos < text.size()) {
    const char c = text[pos];
    if (c == '}') {
      if (pos + 1 < text.size() && text[pos + 1] == '}') {
        pos += 2;
        continue;
      }
      *why = "a '}' outside a placeholder (write '}}')";
      return false;
    }
    if (c != '{') {
      ++pos;
      continue;
    }
    if (pos + 1 < text.size() && text[pos + 1] == '{') {
      pos += 2;
      continue;
    }
    std::size_t end = pos + 1;
    while (end < text.size() && name_char(text[end]))
      ++end;
    if (end >= text.size() || text[end] != '}') {
      *why = "a placeholder is '{' then [A-Za-z0-9_]+ then '}'";
      return false;
    }
    const std::size_t length = end - (pos + 1);
    if (length == 0 || length > 0xff) {
      *why = "a placeholder's name is 1 to 255 characters";
      return false;
    }
    if (out.field_count == max_fields) {
      *why = "more placeholders than log::max_fields";
      return false;
    }
    const std::string_view name = text.substr(pos + 1, length);
    for (std::size_t k = 0; k < out.field_count; ++k)
      if (out.name(k) == name) {
        *why = "a placeholder's name is used twice";
        return false;
      }
    out.names[out.field_count++] = {static_cast<std::uint16_t>(pos + 1),
                                    static_cast<std::uint8_t>(length)};
    pos = end + 1;
  }
  return true;
}

template <level L, category C, message_text S, kind K, bool Quiet, bool Aside, wait_mark W>
consteval site make_site() noexcept {
  static_assert(!(Quiet && Aside), "a site is a status or an aside, not both");
  static_assert(W == wait_mark::none || (K == kind::progress && Aside),
                "a wait is an aside of an operation");
  site s;
  s.lvl = L;
  s.quiet = Quiet;
  s.aside = Aside;
  s.wait = W;
  s.cat = &C; // C is a template parameter object: static storage
  s.kind = K;
  const char* why = nullptr;
  if (!parse_template(S.view(), s, &why))
    malformed_message_template(why);
  // An operation's record keeps its link in the last field slot (decision 0244 item 2).
  if (of_operation(K) && s.field_count > record::link_slot)
    malformed_message_template("an operation's message has at most log::max_fields - 1 fields");
  // A deadline's time left takes the slot after the message's fields (record::wait_left).
  if (W == wait_mark::until && s.field_count >= record::link_slot)
    malformed_message_template("a wait with a deadline has at most log::max_fields - 2 fields");
  return s;
}

} // namespace detail

// The static site of one (level, category, template, kind, quiet: a status's,
// site::quiet; aside: an aside's, site::aside; wait: a wait's, site::wait): records point
// at it.
template <level L, category C, message_text S, kind K = kind::event, bool Quiet = false,
          bool Aside = false, wait_mark W = wait_mark::none>
inline constexpr site site_of = detail::make_site<L, C, S, K, Quiet, Aside, W>();

// The types a field may be passed as (see the header comment).
template <class T>
concept field_arg =
    (std::integral<std::remove_cvref_t<T>> && sizeof(std::remove_cvref_t<T>) <= 8) ||
    std::floating_point<std::remove_cvref_t<T>> ||
    std::same_as<std::remove_cvref_t<T>, time::duration> ||
    std::same_as<std::remove_cvref_t<T>, io::ipv4_address> ||
    std::same_as<std::remove_cvref_t<T>, io::ipv6_address> ||
    std::convertible_to<const T&, std::string_view>;

namespace detail {

// The longest prefix of `s` of at most `room` bytes that does not end inside a UTF-8
// sequence: a cut that would split one backs off to the sequence's first byte.
constexpr std::size_t utf8_prefix(std::string_view s, std::size_t room) noexcept {
  if (s.size() <= room)
    return s.size();
  std::size_t n = room;
  // s[n] is the first byte left out; while it continues a sequence, so does the cut.
  while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xc0) == 0x80)
    --n;
  return n;
}

inline void put_text(record& r, std::size_t index, std::string_view s) noexcept {
  const std::size_t room = text_capacity - r.text_used;
  const std::size_t n = utf8_prefix(s, room);
  for (std::size_t k = 0; k < n; ++k)
    r.texts[r.text_used + k] = s[k];
  r.types[index] = field_type::text;
  r.values[index].text = {r.text_used, static_cast<std::uint8_t>(n), n < s.size()};
  r.text_used = static_cast<std::uint8_t>(r.text_used + n);
}

// Stores `value` as field `index` of `r`.
template <class T>
void put_field(record& r, std::size_t index, const T& value) noexcept {
  using U = std::remove_cvref_t<T>;
  field_value& out = r.values[index];
  field_type& type = r.types[index];
  if constexpr (std::same_as<U, bool>) {
    type = field_type::boolean;
    out.boolean = value;
  } else if constexpr (std::integral<U> && std::is_signed_v<U>) {
    type = field_type::signed_int;
    out.sint = value;
  } else if constexpr (std::integral<U>) {
    type = field_type::unsigned_int;
    out.uint = value;
  } else if constexpr (std::floating_point<U>) {
    type = field_type::real;
    out.real = static_cast<double>(value);
  } else if constexpr (std::same_as<U, time::duration>) {
    type = field_type::duration;
    out.ns = value.ns;
  } else if constexpr (std::same_as<U, io::ipv4_address>) {
    type = field_type::ipv4;
    out.v4 = value.value;
  } else if constexpr (std::same_as<U, io::ipv6_address>) {
    type = field_type::ipv6;
    out.v6 = value.bytes;
  } else if constexpr (std::is_pointer_v<std::decay_t<U>>) {
    const char* p = value; // a pointer (or an array, never null) may be null: empty text
    put_text(r, index, p != nullptr ? std::string_view(p) : std::string_view());
  } else {
    put_text(r, index, std::string_view(value));
  }
}

} // namespace detail
} // namespace vtr::log

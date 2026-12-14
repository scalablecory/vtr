// Percent-decoding (RFC 3986 2.1, 2.4), a path's segments and a query's parameters.
//
// Decoding refuses an invalid escape (a '%' not followed by two hex digits) with
// outcome::invalid_escape; it never passes one through or guesses. Text with no escape is
// returned as it is, borrowed, so decoding the common segment or parameter allocates
// nothing; text with one is decoded into the caller's arena, in one allocation of exactly
// the decoded size.
//
// Splitting comes before decoding: path_segments splits on the raw '/' and query_params on
// the raw '&' and '=', so an encoded "%2F" or "%26" is data inside one segment or value,
// never a delimiter. A router decodes each segment once, after the split.
//
// Query parameters follow the application/x-www-form-urlencoded convention (WHATWG URL
// standard, 5.1): pairs split on '&', a name and value split on the first '=', and '+'
// decoded as a space when `plus::space` is asked for. RFC 3986 gives the query no inner
// structure; this is the convention HTML forms and most servers use.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/allocators/arena.hpp>
#include <vtr/uri/detail/chars.hpp>
#include <vtr/uri/uri.hpp>

namespace vtr::uri {

// What '+' decodes to: itself (RFC 3986, the path) or a space (form-encoded queries).
enum class plus : std::uint8_t { literal, space };

// The decoded length of `text`, or std::nullopt when it holds an invalid escape.
[[nodiscard]] std::optional<std::size_t> decoded_size(std::string_view text) noexcept;

// Decodes `text` into the front of `out`, which holds at least decoded_size(text) bytes
// (text.size() always suffices; `out` may be `text`'s own storage, as decoding never writes
// ahead of what it reads). Returns the decoded length, or std::nullopt (and `out` partly
// written) when `text` holds an invalid escape.
[[nodiscard]] std::optional<std::size_t> decode_into(std::string_view text, std::span<char> out,
                                                     plus mode = plus::literal) noexcept;

// `text` decoded: `text` itself when there is nothing to decode (no '%', and no '+' to
// turn into a space), else a copy decoded into `arena`, which must outlive the result.
// outcome::invalid_escape for an invalid escape (nothing allocated), outcome::no_room when
// the arena cannot hold the decoded copy.
[[nodiscard]] std::expected<std::string_view, outcome>
decode(std::string_view text, alloc::arena_ref arena, plus mode = plus::literal) noexcept;

// Which escapes decodes_to compares as the byte they stand for. `all`: every one (a query
// name, which form-encoding decodes whole). `unreserved`: only an escape of an unreserved
// character (RFC 3986 2.3); an escape of any other byte matches nothing, as a reserved
// character and its escape are not equivalent (2.2, 6.2.2.2): "%3B" is not ';'.
enum class escapes : std::uint8_t { all, unreserved };

// Whether `raw` decodes to exactly `text`, compared as it decodes, with no copy (false
// when `raw` holds an invalid escape, or, under escapes::unreserved, an escape of a byte
// that is not unreserved). For matching a literal against a segment or name.
[[nodiscard]] bool decodes_to(std::string_view raw, std::string_view text,
                              plus mode = plus::literal, escapes which = escapes::all) noexcept;

// The segments of a path (RFC 3986 3.3), each raw (escapes kept): "/a/b/" gives "a", "b"
// and "" (the empty segment after the last '/'); "/" gives one empty segment; a rootless
// "a/b" gives "a" and "b"; the empty path gives none. The path must outlive the iteration.
class path_segments {
public:
  explicit constexpr path_segments(std::string_view path) noexcept : path_(path) {}

  // A forward iterator over the segments; each is a view into the path.
  class iterator {
  public:
    using value_type = std::string_view;
    using difference_type = std::ptrdiff_t;
    constexpr iterator() noexcept = default;
    constexpr std::string_view operator*() const noexcept { return {seg_, len_}; }
    constexpr iterator& operator++() noexcept {
      const char* next = seg_ + len_;
      if (next == end_) {
        seg_ = nullptr; // past the last segment
        len_ = 0;
      } else {
        start(next + 1); // past the '/'
      }
      return *this;
    }
    constexpr iterator operator++(int) noexcept {
      iterator old = *this;
      ++*this;
      return old;
    }
    constexpr bool operator==(const iterator& other) const noexcept { return seg_ == other.seg_; }

  private:
    friend class path_segments;
    constexpr iterator(const char* from, const char* end) noexcept : end_(end) { start(from); }
    constexpr void start(const char* from) noexcept {
      seg_ = from;
      const char* p = from;
      while (p != end_ && *p != '/')
        ++p;
      len_ = static_cast<std::size_t>(p - from);
    }
    const char* seg_ = nullptr; // the current segment; nullptr past the last
    std::size_t len_ = 0;
    const char* end_ = nullptr; // the path's end
  };

  [[nodiscard]] constexpr iterator begin() const noexcept {
    if (path_.empty())
      return end();
    const char* from = path_.data() + (path_.front() == '/' ? 1 : 0);
    return {from, path_.data() + path_.size()};
  }
  [[nodiscard]] constexpr iterator end() const noexcept { return {}; }

private:
  std::string_view path_;
};

// One parameter of a query, raw: `name` and `value` keep their escapes. `has_value` is
// false for a parameter without '=' ("flag" in "a=1&flag").
struct query_param {
  std::string_view name, value;
  bool has_value = false;
};

// The parameters of a query (the text after '?', without it), split on '&' (empty pieces
// skipped) and each on its first '='. The query must outlive the iteration.
class query_params {
public:
  explicit constexpr query_params(std::string_view query) noexcept : query_(query) {}

  // A forward iterator over the parameters.
  class iterator {
  public:
    using value_type = query_param;
    using difference_type = std::ptrdiff_t;
    constexpr iterator() noexcept = default;
    constexpr query_param operator*() const noexcept { return current_; }
    constexpr iterator& operator++() noexcept {
      next();
      return *this;
    }
    constexpr iterator operator++(int) noexcept {
      iterator old = *this;
      next();
      return old;
    }
    constexpr bool operator==(const iterator& other) const noexcept { return at_ == other.at_; }

  private:
    friend class query_params;
    constexpr explicit iterator(std::string_view rest) noexcept : rest_(rest) { next(); }
    // Moves to the next non-empty piece, or past the end (at_ nullptr).
    constexpr void next() noexcept {
      while (!rest_.empty() && rest_.front() == '&')
        rest_.remove_prefix(1);
      if (rest_.empty()) {
        at_ = nullptr;
        return;
      }
      at_ = rest_.data();
      const std::size_t amp = rest_.find('&');
      const std::string_view piece = rest_.substr(0, amp);
      rest_.remove_prefix(amp == std::string_view::npos ? rest_.size() : amp);
      const std::size_t eq = piece.find('=');
      current_ = eq == std::string_view::npos
                     ? query_param{piece, {}, false}
                     : query_param{piece.substr(0, eq), piece.substr(eq + 1), true};
    }
    std::string_view rest_;    // what follows the current parameter
    const char* at_ = nullptr; // the current parameter's start; nullptr past the last
    query_param current_{};
  };

  [[nodiscard]] constexpr iterator begin() const noexcept { return iterator(query_); }
  [[nodiscard]] constexpr iterator end() const noexcept { return {}; }

  // The first parameter whose name decodes to `name` (form-encoded: '+' is a space), or
  // std::nullopt.
  [[nodiscard]] std::optional<query_param> find(std::string_view name) const noexcept {
    for (const query_param q : *this)
      if (decodes_to(q.name, name, plus::space))
        return q;
    return std::nullopt;
  }

private:
  std::string_view query_;
};

} // namespace vtr::uri

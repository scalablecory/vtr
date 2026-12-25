// A pull reader of JSON text (RFC 8259): one token per `next()`, in document order, with
// no document tree and no allocation.
//
// The text is one complete JSON text in caller memory (a request body, a file read
// whole), which must outlive the reader and every view it hands out. Each call validates
// as it goes: the grammar (RFC 8259 2 to 7), every string's UTF-8 (8.1, Unicode 15.0
// Table 3-7) and escapes, surrogate pairs in `\u` escapes (8.2), and the nesting depth.
// Reading a text through to `token::end` therefore proves the whole text valid; an
// invalid text ends in `token::error`, after which `next()` keeps returning it.
//
// Strings and member names are handed out raw: `text()` is the bytes between the quotes,
// escapes undecoded, valid by the time it is handed out. `escaped()` says whether any
// escape is present; `string_value` borrows the input when none is and decodes into the
// caller's buffer when one is (`string.hpp` for the free functions). Numbers are handed
// out as their text; `number.hpp` turns them into integers or doubles, exactly. A number
// that ends with the text inside an array or object is `error::unexpected_end`, as more of
// it may be missing (the -3 of a -3.5). One that is the whole text cannot be told apart.
//
// The options are a template argument, so an unused feature costs nothing:
// - `max_depth`: the most arrays and objects open at once (RFC 8259 9 lets a parser
//   limit nesting); one more is `error::too_deep`. One bit of state per level.
// - `track_path`: keep, per level, the member name or array index of the current value,
//   so `path()` names where the reader is (an error's location as an RFC 6901 JSON
//   Pointer: `pointer.hpp`). A `path_element` per level (a view and an index: 24 bytes
//   on 64-bit targets, 12 on 32-bit ones); without it, none.
//
// Duplicate member names are not detected (RFC 8259 4 leaves them to the application);
// a binding that maps names to members detects them by marking each member it fills.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/json/error.hpp>

namespace vtr::json {

// What `next()` read.
enum class token : std::uint8_t {
  begin_object,
  end_object,
  begin_array,
  end_array,
  key,    // a member name; `text()` is its raw contents. The member's value comes next.
  string, // `text()` is its raw contents
  number, // `text()` is the number's text (RFC 8259 6)
  literal_true,
  literal_false,
  null,
  end,   // the one top-level value was read and only whitespace followed
  error, // the text is not valid JSON: `failure()` says why, `offset()` where
  none,  // no token yet: `current()` before the first `next()`
};

// The reader's compile-time options (see the header comment).
struct reader_options {
  std::size_t max_depth = 64;
  bool track_path = false;
  // Refuses a depth of 0 and one over 65,536 (its state would not be small).
  [[nodiscard]] constexpr bool valid() const noexcept {
    return max_depth >= 1 && max_depth <= 65536;
  }
};

// One step of a path: a member name (raw, as in the text) or an array index.
struct path_element {
  std::string_view key; // data() == nullptr for an array index
  std::size_t index = 0;
  [[nodiscard]] constexpr bool is_index() const noexcept { return key.data() == nullptr; }
};

template <reader_options Options = reader_options{}>
  requires(Options.valid())
class basic_reader {
public:
  static constexpr std::size_t max_depth = Options.max_depth;

  // Reads `text`, which must outlive the reader and every view it returns.
  explicit constexpr basic_reader(std::string_view text) noexcept
      : begin_(text.data()), pos_(text.data()), end_(text.data() + text.size()),
        token_begin_(text.data()) {}

  // Reads the next token. After `token::end` or `token::error`, returns it again.
  token next() noexcept;

  // The token `next()` last returned; `token::none` before the first call (when
  // `failure()` is empty, `offset()` is 0 and `skip()` reads nothing).
  [[nodiscard]] constexpr token current() const noexcept { return current_; }

  // Skips a whole value: after `token::key`, the member's value; after `begin_object` or
  // `begin_array`, everything up to and including the matching end. Returns the last
  // token read (the scalar, the end token, or `token::error`). After any other token it
  // reads nothing and returns `current()`.
  token skip() noexcept;

  // Reads the object that comes next up to its member `name` (as decoded), skipping the
  // others: true with `current()` that member's `token::key`, so that `next()`, `skip()`,
  // `read_next` (bind.hpp) or another `find` takes its value. False when the object has no
  // such member and is read whole, when what comes next is no object and only its first token
  // is read, and after an error, which `failure()` tells apart. Of a name that is there twice
  // the first is taken.
  [[nodiscard]] bool find(std::string_view name) noexcept;

  // Whether the array or object that is open goes on, for a loop over its elements; nothing
  // is read. False when its close comes next, and after `token::end` or an error. A text that
  // breaks here goes on: the next read says what is wrong with it. So a loop that reads in
  // each round ends.
  [[nodiscard]] bool more() const noexcept;

  // Ends the reading for a reason of the caller's: `current()` is `token::error` and
  // `failure()` is `why`, at the current token. Nothing after an error.
  void refuse(error why) noexcept;

  // The text behind the current token, not yet checked.
  [[nodiscard]] constexpr std::string_view rest() const noexcept {
    return {pos_, static_cast<std::size_t>(end_ - pos_)};
  }

  // The current key, string or number token's text (raw: see the header comment); the
  // literal's or bracket's own bytes for the others; empty after `end` and `error`.
  [[nodiscard]] constexpr std::string_view text() const noexcept { return text_; }

  // Whether the current key or string has any `\` escape.
  [[nodiscard]] constexpr bool escaped() const noexcept { return escaped_; }

  // The current key's or string's decoded value: the raw text itself when it has no
  // escape (borrowed from the input), else decoded into `out` (borrowed from it).
  // `error::overflow` when `out` is too small; `text().size()` bytes always suffice.
  [[nodiscard]] std::expected<std::string_view, error>
  string_value(std::span<char> out) const noexcept;

  // Why the text is invalid, after `token::error`; empty otherwise.
  [[nodiscard]] constexpr std::optional<error> failure() const noexcept {
    if (current_ != token::error)
      return std::nullopt;
    return failure_;
  }

  // The byte offset of the current token in the text (of the offending byte after an
  // error; 0 before the first `next()`).
  [[nodiscard]] constexpr std::size_t offset() const noexcept {
    return static_cast<std::size_t>(token_begin_ - begin_);
  }

  // How many arrays and objects are open.
  [[nodiscard]] constexpr std::size_t depth() const noexcept { return depth_; }

  // Where the current token is: for a value (or `key`), the member names and indices
  // that lead to it; for `begin_*` and `end_*`, to the container itself; after an error,
  // to the value being read, or to its container when the error is in a member name or
  // where the container's `,` or close is due (a text cut off right after a value
  // included: `{"a":1` names "", not "/a").
  [[nodiscard]] constexpr std::span<const path_element> path() const noexcept
    requires(Options.track_path)
  {
    std::size_t n = depth_;
    // The innermost level has no element yet: just opened, or a member name failed.
    if (n > 0 && path_[n - 1].key.data() == nullptr && path_[n - 1].index == no_index)
      --n;
    return {path_.data(), n};
  }

private:
  // A path level's index before its first element (an index nobody reaches).
  static constexpr std::size_t no_index = ~std::size_t{0};

  enum class state : std::uint8_t {
    value,           // a value is due (the top level, or after `:` or `,` in an array)
    first_in_array,  // after `[`: a value or `]`
    first_in_object, // after `{`: a member name or `}`
    member_name,     // after `,` in an object: a member name
    colon,           // after a member name: `:` then a value
    after_value,     // after a value inside a container: `,` or the close
    top_done,        // after the top-level value: only whitespace
    finished,        // `end` or `error` was returned
  };

  token fail(error e, const char* where) noexcept;
  // Fails at pos_ where a container's `,` or close is due (after_value, so depth_ > 0): the
  // last value is whole, so the error concerns the container, not that value.
  token fail_between(error e) noexcept;
  token read_value() noexcept;
  token read_key() noexcept;
  token read_string(token kind) noexcept;
  token read_number() noexcept;
  token read_literal(std::string_view word, token kind) noexcept;
  token open(bool object, token kind) noexcept;
  token close(token kind) noexcept;
  void skip_whitespace() noexcept;
  [[nodiscard]] constexpr bool top_is_object() const noexcept {
    return (kinds_[(depth_ - 1) / 64] >> ((depth_ - 1) % 64) & 1u) != 0;
  }
  // After a value ends: the state that follows it.
  constexpr void value_done() noexcept {
    state_ = depth_ == 0 ? state::top_done : state::after_value;
  }

  struct no_path {};
  using path_storage =
      std::conditional_t<Options.track_path, std::array<path_element, max_depth>, no_path>;

  const char* begin_;
  const char* pos_; // the next byte to read
  const char* end_;
  const char* token_begin_; // begin_ until the first next(), then set by every next()
  std::string_view text_;
  std::size_t depth_ = 0;
  // One bit per open level: 1 for an object, 0 for an array. Changed by open and close.
  std::array<std::uint64_t, (max_depth + 63) / 64> kinds_{};
  // Per open level, the current member name or index (track_path only): set when a
  // member name or array element is read, cleared when the level opens.
  [[no_unique_address]] path_storage path_{};
  token current_ = token::none;
  state state_ = state::value;
  error failure_ = error::unexpected_end; // meaningful only while current_ is token::error
  bool escaped_ = false;
};

// The default reader: 64 levels, no path.
using reader = basic_reader<>;

} // namespace vtr::json

#include <vtr/json/detail/reader_impl.hpp>

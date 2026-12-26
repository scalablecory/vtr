// A streaming JSON writer (RFC 8259): calls in document order write text straight into a
// sink, with no document tree and no allocation.
//
// The sink is the caller's: `buffer_sink` writes into a fixed span (a response lease's
// payload, a stack buffer); any type with `bool write(std::string_view) noexcept` that
// takes all of the bytes or none can stand in for it (a chunked stream's buffer). When
// the sink refuses bytes the writer records `error::overflow` and writes nothing more;
// the calls go on being checked, so the caller can finish its walk and look once at the
// end (`failure()`, `complete()`).
//
// What the writer guarantees about its output: it is one valid JSON text once
// `complete()`. Strings and member names are escaped as RFC 8259 7 requires (`"`, `\`
// and U+0000 to U+001F; the short forms where JSON has them, else `\u00XX`) and checked
// to be well-formed UTF-8 (8.1): an ill-formed one is `error::invalid_utf8`. Integers are
// exact; doubles are the shortest text that reads back to the same double
// (`number.hpp`); NaN and infinities have no JSON form and are `error::not_finite`
// (decision 0108 item 6: the application's bug, which a server answers with a 500).
//
// Misuse of the structure (a value where a member name is due, a member name in an
// array, a close that does not match, a second top-level value, nesting past
// `max_depth`) is a broken invariant of the caller's code, not input: it panics
// (decision 0096 item 4).
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/json/error.hpp>

namespace vtr::json {

// Where a writer's text goes: `write` takes all of `bytes` and returns true, or takes
// none and returns false (full).
template <class S>
concept sink = requires(S& s, std::string_view bytes) {
  { s.write(bytes) } noexcept -> std::same_as<bool>;
};

// A sink over a caller's fixed buffer, which must outlive it.
class buffer_sink {
public:
  explicit constexpr buffer_sink(std::span<char> out) noexcept : out_(out) {}

  constexpr bool write(std::string_view bytes) noexcept {
    if (out_.size() - used_ < bytes.size())
      return false;
    if consteval {
      for (const char c : bytes)
        out_[used_++] = c;
    } else {
      if (!bytes.empty())
        __builtin_memcpy(out_.data() + used_, bytes.data(), bytes.size());
      used_ += bytes.size();
    }
    return true;
  }
  // What has been written so far.
  [[nodiscard]] constexpr std::string_view view() const noexcept { return {out_.data(), used_}; }
  [[nodiscard]] constexpr std::size_t size() const noexcept { return used_; }

private:
  std::span<char> out_;
  std::size_t used_ = 0; // bytes of out_ written, from its start
};

// The writer's compile-time options.
struct writer_options {
  std::size_t max_depth = 64; // the most arrays and objects open at once
  // Spaces for each open level, with every element and member on a line of its own: the
  // layout of JavaScript's `JSON.stringify(value, null, indent)`. 0: no space at all.
  std::size_t indent = 0;
  // Refuses a depth of 0 and one over 65,536, and an indent over 10 (as JSON.stringify's).
  [[nodiscard]] constexpr bool valid() const noexcept {
    return max_depth >= 1 && max_depth <= 65536 && indent <= 10;
  }
};

namespace detail {
template <class T>
concept character = std::same_as<T, char> || std::same_as<T, wchar_t> || std::same_as<T, char8_t> ||
                    std::same_as<T, char16_t> || std::same_as<T, char32_t>;

// The integers a writer takes.
template <class T>
concept number = std::integral<T> && !std::same_as<T, bool> && !character<T> && sizeof(T) <= 8;

template <class T>
concept standard_floating =
    std::same_as<T, float> || std::same_as<T, double> || std::same_as<T, long double>;

// What converts to `double` in silence but is not the number meant: a character's code, an
// integer or enumeration of more than 32 bits, which a double may round, and a floating type
// of more than 64 bits but `long double` (`__float128`, `std::float128_t`). It asks for no
// 128-bit type by name: whether `std::integral` holds for `__int128`, or
// `std::floating_point` for `__float128`, depends on the compiler's options and on the
// standard library.
template <class T>
concept misleads_double =
    !number<T> && !std::same_as<T, bool> && !std::is_class_v<T> && !std::is_union_v<T> &&
    !standard_floating<T> && std::convertible_to<T, double> &&
    (character<T> || sizeof(T) > 8 || (sizeof(T) > 4 && !std::floating_point<T>));
} // namespace detail

template <sink Sink = buffer_sink, writer_options Options = writer_options{}>
  requires(Options.valid())
class basic_writer {
public:
  static constexpr std::size_t max_depth = Options.max_depth;

  explicit constexpr basic_writer(Sink out) noexcept : sink_(static_cast<Sink&&>(out)) {}

  void begin_object() noexcept;
  void end_object() noexcept;
  void begin_array() noexcept;
  void end_array() noexcept;

  // A member name; the member's value is the next call. Only inside an object.
  void key(std::string_view name) noexcept;

  // A value: a top-level one, an array element, or a member's after `key`.
  void value(std::string_view text) noexcept;
  void value(const char* text) noexcept { value(std::string_view(text)); }
  template <class T>
    requires std::same_as<T, bool>
  void value(T b) noexcept {
    write_scalar(b ? std::string_view("true") : std::string_view("false"));
  }
  // Any integer type of up to 64 bits but `bool` and the character types. `signed char` and
  // `unsigned char` are integers here (they are `std::int8_t` and `std::uint8_t`). One
  // out-of-line copy per integer type: whether Clang inlines its digit loop into every
  // caller otherwise turns on the size of the sink's write.
  template <detail::number T>
  [[gnu::noinline]] void value(T n) noexcept;
  // A character is not a value, nor is a compiler's 128-bit integer or floating type, or an
  // enumeration of 64 bits: without this, each would reach `value(double)`, `value('a')` as
  // the character's code. Write a character as a string (`value(std::string_view(&c, 1))`),
  // an enumeration as its number (`std::to_underlying`) or by its name (names.hpp, with
  // `json::write`), a longer number as the `double` that it is cast to.
  template <detail::misleads_double T>
  void value(T) = delete;
  void value(double d) noexcept;
  // A float in the digits that read back as it: 0.1f is 0.1, where `value(0.1f)` writes the
  // double that it is, 0.10000000149011612. For a described type's float members too.
  void single(float f) noexcept;
  void null() noexcept { write_scalar("null"); }
  void value(std::nullptr_t) noexcept { null(); }

  // In the place of a value that cannot be written: `why` is the failure, if there is none yet.
  void refuse(error why) noexcept {
    before_value(); // the structure stays checked
    fail(why);
    after_value();
  }

  // The first failure (`overflow`, `invalid_utf8`, `not_finite`, `unnamed_value`, or what the
  // caller refused with), or empty. After one, nothing more is written.
  [[nodiscard]] constexpr std::optional<error> failure() const noexcept {
    if (!failed_)
      return std::nullopt;
    return failure_;
  }
  // Whether the text is one whole value, every container closed, with no failure.
  [[nodiscard]] constexpr bool complete() const noexcept { return done_ && !failed_; }
  // How many arrays and objects are open.
  [[nodiscard]] constexpr std::size_t depth() const noexcept { return depth_; }

  [[nodiscard]] constexpr Sink& out() noexcept { return sink_; }
  [[nodiscard]] constexpr const Sink& out() const noexcept { return sink_; }

private:
  void put(std::string_view bytes) noexcept;
  void fail(error e) noexcept;
  void before_value() noexcept;
  void after_value() noexcept;
  // Begins a line for what comes next, at the depth that is open (`indent` alone).
  void new_line() noexcept
    requires(Options.indent > 0);
  void write_scalar(std::string_view text) noexcept;
  void write_string(std::string_view text) noexcept;
  void open(bool object, char bracket) noexcept;
  void close(bool object, char bracket) noexcept;
  [[nodiscard]] constexpr bool top_is_object() const noexcept {
    return (kinds_[(depth_ - 1) / 64] >> ((depth_ - 1) % 64) & 1u) != 0;
  }

  Sink sink_;
  std::size_t depth_ = 0;
  // One bit per open level: 1 for an object, 0 for an array. Changed by open and close.
  std::array<std::uint64_t, (max_depth + 63) / 64> kinds_{};
  // need_comma_: the open level already holds an element or member. after_key_: a member
  // name was written and its value is due (only with an object open). done_: the
  // top-level value is complete. failed_: failure_ holds the first failure.
  bool need_comma_ = false;
  bool after_key_ = false;
  bool done_ = false;
  bool failed_ = false;
  error failure_ = error::overflow;
};

// The default writer: into a fixed buffer, 64 levels.
using writer = basic_writer<>;

} // namespace vtr::json

#include <vtr/json/detail/writer_impl.hpp>

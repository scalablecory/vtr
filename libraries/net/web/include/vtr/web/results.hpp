// What a handler returns, and the response the router makes of it:
//
//   - `void`: nothing more (a handler that binds `http::response&` writes its own; else an
//     empty 200);
//   - text (`std::string_view`, or a string literal): 200, text/plain, the text as the body;
//   - `web::status` or a status tag (`web::not_found()`): that status, with its reason
//     phrase as a text body for 4xx and 5xx and no body otherwise; a runtime 401 names no
//     challenge and is answered 500 Internal Server Error (RFC 9110 15.5.2);
//   - `web::unauthorized<"Bearer">()`: 401 with `WWW-Authenticate: Bearer` and its reason
//     phrase; a 401 result alternative names its challenge at compile time;
//   - `web::status_of<409, "not_available">` and `web::unauthorized<"Bearer", "wrong_password">`:
//     an outcome with a word, which is its text in place of the reason phrase;
//   - `web::unavailable(seconds)`: 503 with Retry-After, and its reason phrase;
//   - `web::result<T, Errors...>`: a T as above, or one of the statuses `Errors...` declares
//     (any status when it declares none);
//   - a type an adapter writes (`body_writer`, below: with `<vtr/web/json.hpp>`, a
//     JSON-described type or a `std::span` of them, as 200 application/json);
//   - `web::created(value, location)`: 201 with `value` written as above, and a Location
//     field when `location` is not empty (500 when it holds a byte no URI-reference does, or the
//     response has no room for the field).
//
// An API whose refusals have a form of their own, as {"error":"not_found"}, writes it once, in a
// web::refusal_handler (refusals.hpp).
//
// A body with no buffer left for it (http's response::write goes on past the response
// buffer until the pool refuses) is a 500 with no body. Statuses outside 200
// to 599 are the server's to refuse (it answers 500).
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/web/detail/pattern.hpp>

namespace vtr::web {

// A response status (RFC 9110 15).
struct status {
  std::uint16_t code = 200;
};

namespace detail {
// What stands in the place of the content type of a refusal whose body is not written yet
// (detail/refuse.hpp): a NUL, which no content type has, and the outcome's word.
template <fixed_string Word>
struct refusal_mark {
  static consteval bool valid() noexcept {
    for (const char c : Word.view())
      if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
        return false;
    return true;
  }
  static_assert(valid(), "web: an outcome's word is text without control characters");
  static constexpr auto text = [] {
    struct out_t {
      char at[Word.length() + 1]{};
    } out{};
    for (std::size_t i = 0; i < Word.length(); ++i)
      out.at[i + 1] = Word.text[i];
    return out;
  }();
  static constexpr std::string_view value{text.at, Word.length() + 1};
};
} // namespace detail

// A status as a type, for web::result's declared outcomes: `status_of<404>` is what
// web::not_found() returns. A 401 names its challenge: status_of<401> cannot be named.
// `Word` tells a program that calls which 409 it is, `status_of<409, "not_available">`: it is
// the text of the body, or a refusal_handler (refusals.hpp) puts it into the API's own form.
template <std::uint16_t Code, fixed_string Word = "">
struct status_of {
  static_assert(Code >= 200 && Code <= 599, "web: a handler's status is 200 to 599");
  static_assert(Code != 401,
                "web::status_of: a 401 names its challenge: use web::unauthorized<...>()");
  static_assert(Code >= 400 || Word.length() == 0,
                "web::status_of: the word is for a refusal, 400 to 599");
  static constexpr std::uint16_t code = Code;
  static constexpr std::string_view mark = detail::refusal_mark<Word>::value;
  // One with a word is no web::status, which has no place for it.
  constexpr operator status() const noexcept // NOLINT(google-explicit-constructor)
    requires(Word.length() == 0)
  {
    return {Code};
  }
};

namespace detail {
// Whether `text` is a challenge for WWW-Authenticate (RFC 9110 11.6.1): an auth-scheme
// (a token), optionally followed by a space and a token68 or auth-params, with no control
// byte and no space at either end. Checked while compiling for unauthorized_t.
consteval bool valid_challenge(std::string_view text) noexcept {
  if (text.empty() || text.front() == ' ' || text.back() == ' ')
    return false;
  for (const char c : text)
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
      return false;
  const std::size_t space = text.find(' ');
  if (!is_token(text.substr(0, space)))
    return false;
  return space == std::string_view::npos ||
         text.find_first_not_of(' ', space + 1) != std::string_view::npos;
}
} // namespace detail

// 401 Unauthorized (RFC 9110 15.5.2) with its WWW-Authenticate challenge (RFC 9110
// 11.6.1), named at compile time: `web::unauthorized<"Bearer">()`. The challenge must be
// an auth-scheme (a token), optionally followed by its parameters. `Word` as status_of's:
// `web::unauthorized<"Bearer", "wrong_password">()`.
template <fixed_string Challenge, fixed_string Word = "">
struct unauthorized_t {
  static_assert(detail::valid_challenge(Challenge.view()),
                "web::unauthorized: a 401 names its challenge: an auth-scheme and optional "
                "parameters (RFC 9110 11.6.1), as web::unauthorized<\"Bearer\">()");
  static constexpr std::uint16_t code = 401;
  static constexpr std::string_view challenge = Challenge.view();
  static constexpr std::string_view mark = detail::refusal_mark<Word>::value;
};

using created_t = status_of<201>;
using no_content_t = status_of<204>;
using bad_request_t = status_of<400>;
using forbidden_t = status_of<403>;
using not_found_t = status_of<404>;
using conflict_t = status_of<409>;
using unprocessable_t = status_of<422>;
using insufficient_storage_t = status_of<507>;

constexpr created_t created() noexcept { return {}; }
constexpr no_content_t no_content() noexcept { return {}; }
constexpr bad_request_t bad_request() noexcept { return {}; }
template <fixed_string Challenge, fixed_string Word = "">
constexpr unauthorized_t<Challenge, Word> unauthorized() noexcept {
  return {};
}
constexpr forbidden_t forbidden() noexcept { return {}; }
constexpr not_found_t not_found() noexcept { return {}; }
constexpr conflict_t conflict() noexcept { return {}; }
constexpr unprocessable_t unprocessable() noexcept { return {}; }
// 507 (RFC 4918 11.5): the server cannot store what the request asks it to keep.
constexpr insufficient_storage_t insufficient_storage() noexcept { return {}; }

// 201 Created (RFC 9110 15.3.2) with `value` as its body, written as a handler's 200
// result would be, and a Location field (RFC 9110 10.2.2) when `location` is not empty.
// `location` must outlive the response (a literal, or text in the request's arena), and be
// a URI-reference (RFC 3986 4.1: percent-encode spaces and non-ASCII bytes). One holding a
// byte no URI-reference holds (a control, a space, '"', non-ASCII, a '%' not followed by
// two hex digits), or a response with no room for the field, answers 500 with its reason
// instead (detail::write_location), since a 201 without its Location would name the
// request's target as the resource created. Only the bytes are checked, not the
// grammar's structure. The status line and Content-Type use the prepared 201 head; the
// Location field follows it at run time.
template <class T>
struct created_with {
  T value{};
  std::string_view location;
};
template <class T>
constexpr created_with<T>
created(T value, std::string_view location = {}) noexcept(std::is_nothrow_move_constructible_v<T>) {
  return {std::move(value), location};
}

// A result type an adapter component writes (`vtr::web-json`'s `<vtr/web/json.hpp>`
// specializes it), with `enabled` true and
//   static void write(http::response& rs, const R& value) noexcept;
// which writes the body and its content type, or answers 500 with no body when it cannot
// (no buffer left for the body). A program that includes no adapter has
// none of this code.
template <class R>
struct body_writer {
  static constexpr bool enabled = false;
};

// 503 Service Unavailable with Retry-After (RFC 9110 15.6.4, 10.2.3): the service will
// answer after `retry_after_s` seconds (a time not yet synchronized, say). The field's
// value is the seconds rounded up to a power of two, at most 2^17 (a day and a half), from
// constant text: a response holds no storage of its own for it.
struct unavailable_t {
  static constexpr std::uint16_t code = 503;
  static constexpr std::string_view mark = detail::refusal_mark<"">::value;
  std::uint32_t retry_after_s = 1;
};
constexpr unavailable_t unavailable(std::uint32_t retry_after_s) noexcept {
  return {retry_after_s};
}

namespace detail {
template <class T>
struct is_status_of : std::false_type {};
template <std::uint16_t C, fixed_string Word>
struct is_status_of<status_of<C, Word>> : std::true_type {};
template <class T>
struct is_unauthorized : std::false_type {};
template <fixed_string Challenge, fixed_string Word>
struct is_unauthorized<unauthorized_t<Challenge, Word>> : std::true_type {};
// Whether two of a result's declared outcomes have one status: it then keeps which it holds.
template <class... Errors>
consteval bool share_a_code() noexcept {
  const std::uint16_t codes[] = {Errors::code..., 0};
  for (std::size_t i = 0; i < sizeof...(Errors); ++i)
    for (std::size_t j = 0; j < i; ++j)
      if (codes[i] == codes[j])
        return true;
  return false;
}
// The place of the first `Want` among `Errors`; their number when it is none.
template <class Want, class... Errors>
consteval std::uint8_t place_among() noexcept {
  static_assert(sizeof...(Errors) < 256, "web::result: fewer than 256 declared outcomes");
  std::uint8_t at = 0;
  (void)((std::same_as<Want, Errors> || (++at, false)) || ...);
  return at;
}
// The outcome's word; empty for one without.
template <class E>
inline constexpr bool has_word = E::mark.size() > 1;
// A declared outcome of web::result: a status_of, unauthorized_t, or unavailable_t.
template <class T>
inline constexpr bool is_outcome =
    is_status_of<T>::value || is_unauthorized<T>::value || std::same_as<T, unavailable_t>;
struct no_retry {};
struct no_choice {};
} // namespace detail

// A value of T (200) or a status: one of `Errors...` (status_of, unauthorized_t or
// unavailable_t types) when it declares any, so that an undeclared outcome does not
// compile, or any status when it declares none. A 401 is an unauthorized_t<Challenge>,
// named at compile time; status_of<401> does not compile. Only a T makes one that has a
// value: a status of 0, which a failed request to another server leaves behind, is a 500. A
// discriminant and a T, no heap and no variant; T is default-constructible.
template <class T, class... Errors>
class result {
  static_assert((detail::is_outcome<Errors> && ...),
                "web::result: the declared outcomes are web::status_of, web::unauthorized_t "
                "or web::unavailable_t types");
  static constexpr bool retries = (std::same_as<Errors, unavailable_t> || ...);
  static constexpr bool several = detail::share_a_code<Errors...>();

public:
  constexpr result(T value) noexcept(std::is_nothrow_move_constructible_v<T>) // NOLINT
      : value_(std::move(value)) {}
  // One that declares nothing takes no outcome with a word: it could not say it.
  template <std::uint16_t C, fixed_string Word>
    requires((sizeof...(Errors) == 0 && Word.length() == 0) ||
             (std::same_as<status_of<C, Word>, Errors> || ...))
  constexpr result(status_of<C, Word>) noexcept : code_(C) { // NOLINT(google-explicit-constructor)
    if constexpr (several)
      which_ = detail::place_among<status_of<C, Word>, Errors...>();
  }
  constexpr result(status outcome) noexcept // NOLINT(google-explicit-constructor)
    requires(sizeof...(Errors) == 0)
      : code_(outcome.code == 0 ? 500 : outcome.code) {}
  constexpr result(unavailable_t outcome) noexcept // NOLINT(google-explicit-constructor)
    requires retries
      : code_(unavailable_t::code), retry_(outcome.retry_after_s) {
    if constexpr (several)
      which_ = detail::place_among<unavailable_t, Errors...>();
  }
  template <class E>
    requires(detail::is_unauthorized<E>::value && (std::same_as<E, Errors> || ...))
  constexpr result(E) noexcept : code_(E::code) { // NOLINT(google-explicit-constructor)
    if constexpr (several)
      which_ = detail::place_among<E, Errors...>();
  }

  // Whether it holds a T (status 200).
  [[nodiscard]] constexpr bool has_value() const noexcept { return code_ == 0; }
  // The T; only when has_value().
  [[nodiscard]] constexpr const T& operator*() const& noexcept { return value_; }
  [[nodiscard]] constexpr T&& operator*() && noexcept { return std::move(value_); }
  [[nodiscard]] constexpr const T* operator->() const noexcept { return &value_; }
  // What it holds in place of a T, for a caller that answers with that alone (a web::filter's
  // result, whose T is never written); only without has_value().
  [[nodiscard]] constexpr result<std::string_view, Errors...> refusal() const noexcept {
    result<std::string_view, Errors...> out{std::string_view{}};
    out.code_ = code_;
    out.retry_ = retry_;
    out.which_ = which_;
    return out;
  }
  // The status: 200 with a T.
  [[nodiscard]] constexpr std::uint16_t code() const noexcept { return code_ == 0 ? 200 : code_; }
  // The unavailable_t it holds, when it declares one and holds it.
  [[nodiscard]] constexpr std::optional<unavailable_t> unavailable() const noexcept {
    if constexpr (retries)
      if (holds<unavailable_t>())
        return unavailable_t{retry_};
    return std::nullopt;
  }
  // Its 401's WWW-Authenticate challenge, when it declares one and holds it; else empty.
  [[nodiscard]] constexpr std::string_view challenge() const noexcept {
    std::string_view out{};
    (
        [&] {
          if constexpr (detail::is_unauthorized<Errors>::value)
            if (holds<Errors>())
              out = Errors::challenge;
        }(),
        ...);
    return out;
  }
  // The word of the outcome that it holds; else empty. It lives as long as the program.
  [[nodiscard]] constexpr std::string_view word() const noexcept { return mark().substr(1); }
  // For the router: the outcome's detail::refusal_mark.
  [[nodiscard]] constexpr std::string_view mark() const noexcept {
    std::string_view out = detail::refusal_mark<"">::value;
    (
        [&] {
          if constexpr (detail::has_word<Errors>)
            if (holds<Errors>())
              out = Errors::mark;
        }(),
        ...);
    return out;
  }

private:
  template <class, class...>
  friend class result; // refusal()
  // Whether it holds the declared outcome E.
  template <class E>
  [[nodiscard]] constexpr bool holds() const noexcept {
    if constexpr (several)
      return code_ == E::code && which_ == detail::place_among<E, Errors...>();
    else
      return code_ == E::code;
  }
  T value_{};
  std::uint16_t code_ = 0; // 0: the T, set by no constructor from a status
  // An unavailable_t's seconds; only a result that declares one has it.
  [[no_unique_address]] std::conditional_t<retries, std::uint32_t, detail::no_retry> retry_{};
  // The place of the outcome it holds; only a result with two of one status has it.
  [[no_unique_address]] std::conditional_t<several, std::uint8_t, detail::no_choice> which_{};
};

} // namespace vtr::web

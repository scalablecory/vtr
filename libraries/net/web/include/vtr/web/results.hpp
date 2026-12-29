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
//   - `web::unavailable(seconds)`: 503 with Retry-After, and its reason phrase;
//   - `web::result<T, Errors...>`: a T as above, or one of the statuses `Errors...` declares
//     (any status when it declares none);
//   - a type an adapter writes (`body_writer`, below: with `<vtr/web/json.hpp>`, a
//     JSON-described type or a `std::span` of them, as 200 application/json);
//   - `web::created(value, location)`: 201 with `value` written as above, and a Location
//     field when `location` is not empty (500 when it holds a byte no URI-reference does, or the
//     response has no room for the field).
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

// A status as a type, for web::result's declared outcomes: `status_of<404>` is what
// web::not_found() returns. A 401 names its challenge: status_of<401> cannot be named.
template <std::uint16_t Code>
struct status_of {
  static_assert(Code >= 200 && Code <= 599, "web: a handler's status is 200 to 599");
  static_assert(Code != 401,
                "web::status_of: a 401 names its challenge: use web::unauthorized<...>()");
  static constexpr std::uint16_t code = Code;
  constexpr operator status() const noexcept {
    return {Code};
  } // NOLINT(google-explicit-constructor)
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
// an auth-scheme (a token), optionally followed by its parameters.
template <fixed_string Challenge>
struct unauthorized_t {
  static_assert(detail::valid_challenge(Challenge.view()),
                "web::unauthorized: a 401 names its challenge: an auth-scheme and optional "
                "parameters (RFC 9110 11.6.1), as web::unauthorized<\"Bearer\">()");
  static constexpr std::uint16_t code = 401;
  static constexpr std::string_view challenge = Challenge.view();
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
template <fixed_string Challenge>
constexpr unauthorized_t<Challenge> unauthorized() noexcept {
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
  std::uint32_t retry_after_s = 1;
};
constexpr unavailable_t unavailable(std::uint32_t retry_after_s) noexcept {
  return {retry_after_s};
}

namespace detail {
template <class T>
struct is_status_of : std::false_type {};
template <std::uint16_t C>
struct is_status_of<status_of<C>> : std::true_type {};
template <class T>
struct is_unauthorized : std::false_type {};
template <fixed_string Challenge>
struct is_unauthorized<unauthorized_t<Challenge>> : std::true_type {};
// The challenges among a result's declared outcomes, in declaration order.
template <class... Errors>
inline constexpr std::size_t challenge_count =
    (std::size_t{is_unauthorized<Errors>::value} + ... + 0);
template <class Want, class E>
consteval void locate_challenge(std::size_t& seen, std::size_t& found) noexcept {
  if constexpr (is_unauthorized<E>::value) {
    if constexpr (std::same_as<Want, E>)
      found = seen;
    ++seen;
  }
}
template <class Want, class... Errors>
consteval std::size_t challenge_index() noexcept {
  std::size_t seen = 0, found = 0;
  (locate_challenge<Want, Errors>(seen, found), ...);
  return found;
}
template <class E>
constexpr void take_challenge(std::size_t& seen, std::size_t want, std::string_view& out) noexcept {
  if constexpr (is_unauthorized<E>::value) {
    if (seen == want)
      out = E::challenge;
    ++seen;
  }
}
template <class... Errors>
constexpr std::string_view challenge_at(std::size_t want) noexcept {
  std::string_view out{};
  std::size_t seen = 0;
  (take_challenge<Errors>(seen, want, out), ...);
  return out;
}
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
  static constexpr std::size_t challenges = detail::challenge_count<Errors...>;

public:
  constexpr result(T value) noexcept(std::is_nothrow_move_constructible_v<T>) // NOLINT
      : value_(std::move(value)) {}
  template <std::uint16_t C>
    requires(sizeof...(Errors) == 0 || (std::same_as<status_of<C>, Errors> || ...))
  constexpr result(status_of<C>) noexcept : code_(C) {} // NOLINT(google-explicit-constructor)
  constexpr result(status outcome) noexcept             // NOLINT(google-explicit-constructor)
    requires(sizeof...(Errors) == 0)
      : code_(outcome.code == 0 ? 500 : outcome.code) {}
  constexpr result(unavailable_t outcome) noexcept // NOLINT(google-explicit-constructor)
    requires retries
      : code_(unavailable_t::code), retry_(outcome.retry_after_s) {}
  template <class E>
    requires(detail::is_unauthorized<E>::value && (std::same_as<E, Errors> || ...))
  constexpr result(E) noexcept : code_(E::code) { // NOLINT(google-explicit-constructor)
    if constexpr (challenges > 1)
      which_ = static_cast<std::uint8_t>(detail::challenge_index<E, Errors...>());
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
      if (code_ == unavailable_t::code)
        return unavailable_t{retry_};
    return std::nullopt;
  }
  // Its 401's WWW-Authenticate challenge, when it declares one and holds it; else empty.
  [[nodiscard]] constexpr std::string_view challenge() const noexcept {
    if constexpr (challenges != 0) {
      if (code_ == 401) {
        if constexpr (challenges > 1)
          return detail::challenge_at<Errors...>(which_);
        else
          return detail::challenge_at<Errors...>(0);
      }
    }
    return {};
  }

private:
  template <class, class...>
  friend class result; // refusal()
  T value_{};
  std::uint16_t code_ = 0; // 0: the T, set by no constructor from a status
  // An unavailable_t's seconds; only a result that declares one has it.
  [[no_unique_address]] std::conditional_t<retries, std::uint32_t, detail::no_retry> retry_{};
  // Which declared unauthorized_t it holds; only a result with more than one has it.
  [[no_unique_address]]
  std::conditional_t<(challenges > 1), std::uint8_t, detail::no_choice> which_{};
};

} // namespace vtr::web

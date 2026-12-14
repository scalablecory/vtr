// What a handler returns, and the response the router makes of it:
//
//   - `void`: nothing more (a handler that binds `http::response&` writes its own; else an
//     empty 200);
//   - text (`std::string_view`, or a string literal): 200, text/plain, the text as the body;
//   - `web::status` or a status tag (`web::not_found()`): that status, with its reason
//     phrase as a text body for 4xx and 5xx and no body otherwise;
//   - `web::result<T, Errors...>`: a T as above, or one of the statuses `Errors...` declares
//     (any status when it declares none).
//
// A body that does not fit the response buffer is a 500 with no body. Statuses outside 200
// to 599 are the server's to refuse (it answers 500).
#pragma once

#include <concepts>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>

namespace vtr::web {

// A response status (RFC 9110 15).
struct status {
  std::uint16_t code = 200;
};

// A status as a type, for web::result's declared outcomes: `status_of<404>` is what
// web::not_found() returns.
template <std::uint16_t Code>
struct status_of {
  static_assert(Code >= 200 && Code <= 599, "web: a handler's status is 200 to 599");
  static constexpr std::uint16_t code = Code;
  constexpr operator status() const noexcept {
    return {Code};
  } // NOLINT(google-explicit-constructor)
};

using created_t = status_of<201>;
using no_content_t = status_of<204>;
using bad_request_t = status_of<400>;
using unauthorized_t = status_of<401>;
using forbidden_t = status_of<403>;
using not_found_t = status_of<404>;
using conflict_t = status_of<409>;
using unprocessable_t = status_of<422>;

constexpr created_t created() noexcept { return {}; }
constexpr no_content_t no_content() noexcept { return {}; }
constexpr bad_request_t bad_request() noexcept { return {}; }
constexpr unauthorized_t unauthorized() noexcept { return {}; }
constexpr forbidden_t forbidden() noexcept { return {}; }
constexpr not_found_t not_found() noexcept { return {}; }
constexpr conflict_t conflict() noexcept { return {}; }
constexpr unprocessable_t unprocessable() noexcept { return {}; }

namespace detail {
template <class T>
struct is_status_of : std::false_type {};
template <std::uint16_t C>
struct is_status_of<status_of<C>> : std::true_type {};
} // namespace detail

// A value of T (200) or a status: one of `Errors...` (status_of types) when it declares
// any, so that an undeclared outcome does not compile, or any status when it declares
// none. A discriminant and a T, no heap and no variant; T is default-constructible.
template <class T, class... Errors>
class result {
  static_assert((detail::is_status_of<Errors>::value && ...),
                "web::result: the declared outcomes are web::status_of types");

public:
  constexpr result(T value) noexcept(std::is_nothrow_move_constructible_v<T>) // NOLINT
      : value_(std::move(value)) {}
  template <std::uint16_t C>
    requires(sizeof...(Errors) == 0 || (std::same_as<status_of<C>, Errors> || ...))
  constexpr result(status_of<C>) noexcept : code_(C) {} // NOLINT(google-explicit-constructor)
  constexpr result(status outcome) noexcept             // NOLINT(google-explicit-constructor)
    requires(sizeof...(Errors) == 0)
      : code_(outcome.code) {}

  // Whether it holds a T (status 200).
  [[nodiscard]] constexpr bool has_value() const noexcept { return code_ == 0; }
  // The T; only when has_value().
  [[nodiscard]] constexpr const T& operator*() const noexcept { return value_; }
  [[nodiscard]] constexpr const T* operator->() const noexcept { return &value_; }
  // The status: 200 with a T.
  [[nodiscard]] constexpr std::uint16_t code() const noexcept { return code_ == 0 ? 200 : code_; }

private:
  T value_{};
  std::uint16_t code_ = 0; // 0: the T
};

} // namespace vtr::web

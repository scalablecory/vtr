// What a result says about how its call ended (decision 0252 item 4): one rule for a time
// limit (within.hpp) and for a race (exec::first_answer). A "no" is
//
//   - false;
//   - an empty std::optional;
//   - a std::expected with an error;
//   - `canceled` or `timed_out` in a code: the result itself, or what outcome_of finds in it.
//
// Anything else is an answer. For a type of your own that holds its code, write outcome_of
// beside it; it is found by argument-dependent lookup and returns a reference:
//
//   inline status& outcome_of(result& answer) noexcept { return answer.code; }
//
// The code's enumeration has `canceled` and `timed_out`.
#pragma once

#include <concepts>
#include <type_traits>
#include <utility>
#include <vtr/io/completion.hpp>

namespace vtr::io {

// A completion's outcome is its status.
template <class T>
constexpr outcome<T>& outcome_of(completion<T>& done) noexcept {
  return done.status;
}

namespace detail {

template <class R>
concept holds_expected = requires(R& r) {
  typename R::unexpected_type;
  { r.has_value() } -> std::same_as<bool>;
  { r.error() } -> std::same_as<typename R::error_type&>;
};
template <class R>
concept names_outcome = requires(R& r) {
  outcome_of(r);
  requires std::is_lvalue_reference_v<decltype(outcome_of(r))>;
};
// A std::optional and a std::expected.
template <class R>
concept maybe_value = requires(const R& r) {
  { r.has_value() } -> std::same_as<bool>;
};

// The type of the code that says how a call ended; void when there is none to be found.
template <class R>
struct outcome_code {
  using type = void;
};
template <class R>
  requires std::is_enum_v<R>
struct outcome_code<R> {
  using type = R;
};
template <holds_expected R>
struct outcome_code<R> : outcome_code<typename R::error_type> {};
template <class R>
  requires(!holds_expected<R> && !std::is_enum_v<R> && names_outcome<R>)
struct outcome_code<R>
    : outcome_code<std::remove_cvref_t<decltype(outcome_of(std::declval<R&>()))>> {};

template <class E>
concept names_limit = requires {
  { E::canceled } -> std::convertible_to<E>;
  { E::timed_out } -> std::convertible_to<E>;
};

} // namespace detail

// Whether a result of this type can be a "no".
template <class R>
inline constexpr bool can_say_no = std::same_as<R, bool> || detail::maybe_value<R> ||
                                   detail::names_limit<typename detail::outcome_code<R>::type>;

// Whether this result is an answer, not a "no".
template <class R>
[[nodiscard]] constexpr bool is_answer(R& result) noexcept {
  if constexpr (std::same_as<R, bool>)
    return result;
  else if constexpr (detail::maybe_value<R>)
    return result.has_value();
  else if constexpr (std::is_enum_v<R> && detail::names_limit<R>)
    return result != R::canceled && result != R::timed_out;
  else if constexpr (!std::is_enum_v<R> && detail::names_outcome<R>)
    return is_answer(outcome_of(result));
  else
    return true;
}

} // namespace vtr::io

// A handler's signature, as the table and the router read it: its result, its parameters,
// the class of a member-function handler, and which parameters are path captures and of
// what kind. A handler is a function pointer, a member-function pointer (a controller's
// handler, called on the router's state object of its class), or a captureless lambda.
#pragma once

#include <cstdint>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vtr/web/bind.hpp>
#include <vtr/web/detail/pattern.hpp>

// Written after an immediately invoked lambda's parameter list (`[&]<...>(...)
// VTR_WEB_FOLD {`): the lambda is inlined where it is called. The matcher's and the
// binder's folds over a table are such lambdas, and both compilers otherwise outline some
// of them, each call then building a closure of pointers on the stack per request.
#define VTR_WEB_FOLD __attribute__((always_inline))

namespace vtr::web {
template <class T>
class handler_task; // handler_task.hpp
} // namespace vtr::web

namespace vtr::web::detail {

template <class... T>
struct type_list {};

// Whether a handler's result is a handler_task (a coroutine handler).
template <class R>
struct is_handler_task : std::false_type {};
template <class T>
struct is_handler_task<handler_task<T>> : std::true_type {};

// Whether parameter A asks for the whole request body: a described type (body_parameter)
// or web::body_bytes, by value or const reference.
template <class A>
consteval bool whole_body_param() noexcept {
  using U = std::remove_cvref_t<A>;
  if constexpr (!std::same_as<A, U> && !std::same_as<A, const U&>)
    return false;
  else
    return body_parameter<U>::enabled || std::same_as<U, body_bytes>;
}
// Whether parameter A is the streaming reader, web::body_reader& (request_body.hpp).
template <class A>
constexpr bool body_reader_param = std::same_as<A, body_reader&>;

// Whether a handler's parameters (a std::tuple) ask for the request body: the router then
// is a pulling handler, pulling the whole body for a whole-body route and handing a
// body_reader route the stream, and looking for body_answered in a binding's status.
template <class Args>
struct reads_body : std::false_type {};
template <class... A>
struct reads_body<std::tuple<A...>>
    : std::bool_constant<((whole_body_param<A>() || body_reader_param<A>) || ...)> {};
// Whether a handler's parameters ask for the whole body (pulled before the binding).
template <class Args>
struct expects_whole_body : std::false_type {};
template <class... A>
struct expects_whole_body<std::tuple<A...>> : std::bool_constant<(whole_body_param<A>() || ...)> {};
// Whether a handler's parameters ask for a body_reader& (the body streamed as it arrives).
template <class Args>
struct streams_body : std::false_type {};
template <class... A>
struct streams_body<std::tuple<A...>> : std::bool_constant<(body_reader_param<A> || ...)> {};

// A table with no streaming body route has no body_reader to pass through dispatch. Its
// name avoids `body_reader`, which a footprint gate forbids in a program without one.
struct no_reader {};

// R(A...) as a function pointer, a member-function pointer (`object` its class) or a
// closure's call operator (`object` void: the closure is called directly).
template <class F>
struct callable;
template <class R, class... A>
struct callable<R (*)(A...)> {
  using result = R;
  using args = std::tuple<A...>;
  using object = void;
};
template <class R, class... A>
struct callable<R (*)(A...) noexcept> : callable<R (*)(A...)> {};
template <class R, class C, class... A>
struct callable<R (C::*)(A...)> {
  using result = R;
  using args = std::tuple<A...>;
  using object = C;
};
template <class R, class C, class... A>
struct callable<R (C::*)(A...) noexcept> : callable<R (C::*)(A...)> {};
template <class R, class C, class... A>
struct callable<R (C::*)(A...) const> {
  using result = R;
  using args = std::tuple<A...>;
  using object = const C;
};
template <class R, class C, class... A>
struct callable<R (C::*)(A...) const noexcept> : callable<R (C::*)(A...) const> {};

template <class F>
concept closure = std::is_class_v<F> && requires { &F::operator(); };

template <class F>
struct handler_traits : callable<F> {
  static constexpr bool is_closure = false;
};
template <closure F>
struct handler_traits<F> : callable<decltype(&F::operator())> {
  using object = void;
  static constexpr bool is_closure = true;
};

template <class H>
using traits_of = handler_traits<std::remove_cvref_t<decltype(H::handler)>>;

template <class T>
concept web_query = requires { T::is_web_query; };
template <class T>
concept web_field = requires { T::is_web_field; };

// An events route's handler (<vtr/web/events.hpp>, which a table with one includes):
// declared here so the table and the router can tell an events route from another without
// including its writer.
template <auto Fn>
struct event_route;
template <class H>
struct is_event_route : std::false_type {};
template <auto Fn>
struct is_event_route<event_route<Fn>> : std::true_type {};

// A type a capture binds: an integer, bool, text, or a from_text type.
template <class U>
constexpr bool capture_type =
    std::is_integral_v<U> || std::same_as<U, std::string_view> || from_text<U>;

// Whether parameter P binds a path capture. A non-const reference never does (the state,
// the arena, the response), nor a query, nor a const reference to a class without
// from_text (the request, a const state).
template <class P>
constexpr bool is_capture_param = [] {
  using U = std::remove_cvref_t<P>;
  if constexpr (std::is_lvalue_reference_v<P> && !std::is_const_v<std::remove_reference_t<P>>)
    return false;
  else if constexpr (web_query<U>)
    return false;
  else
    return capture_type<U>;
}();

// The character types (signed and unsigned char are std::int8_t and std::uint8_t: numbers).
template <class T>
constexpr bool is_char_type =
    std::same_as<T, char> || std::same_as<T, wchar_t> || std::same_as<T, char8_t> ||
    std::same_as<T, char16_t> || std::same_as<T, char32_t>;

// The capture kind a value of type U is matched as.
template <class U>
consteval seg_kind kind_of() noexcept {
  static_assert(!is_char_type<U>, "web: a capture or query does not bind a character type");
  if constexpr (std::same_as<U, bool>)
    return seg_kind::boolean;
  else if constexpr (std::is_integral_v<U> && std::is_unsigned_v<U>)
    return seg_kind::digits;
  else if constexpr (std::is_integral_v<U>)
    return seg_kind::signed_digits;
  else
    return seg_kind::text;
}

// The capture parameters of a handler, in order: how many, and each one's kind and
// whether it is a std::string_view (what a catch-all needs).
template <class Args>
struct capture_params;
// One capture parameter: its kind, and whether it is a std::string_view.
struct capture_entry {
  seg_kind kind = seg_kind::text;
  bool text_view = false;
};

template <class P>
consteval capture_entry entry_of() noexcept {
  if constexpr (is_capture_param<P>) {
    using U = std::remove_cvref_t<P>;
    return {kind_of<U>(), std::same_as<U, std::string_view>};
  } else {
    return {};
  }
}

template <class... A>
struct capture_params<std::tuple<A...>> {
  static constexpr std::size_t count = (std::size_t{0} + ... + (is_capture_param<A> ? 1 : 0));
  using entry = capture_entry;
  static constexpr auto entries = [] {
    struct out_t {
      entry at[count == 0 ? 1 : count]{};
    } out{};
    const entry all[] = {entry_of<A>()..., entry{}};
    const bool is[] = {is_capture_param<A>..., false};
    std::size_t k = 0;
    for (std::size_t i = 0; i < sizeof...(A); ++i)
      if (is[i])
        out.at[k++] = all[i];
    return out;
  }();
};

} // namespace vtr::web::detail

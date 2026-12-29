// What a handler's parameters bind to. The router reads a handler's parameter types and
// gives each its value; any order is allowed:
//
//   - `S&` or `const S&`: a state object the router was built with (one per type);
//   - `web::arena&`: the request's arena, for what the handler allocates for the request;
//   - `const http::request&`, `http::response&`: the request (its head, the request's
//     arena and stop) and the response themselves. The request a handler binds has an empty
//     body whichever routes stand beside it: a body comes only through a body parameter;
//   - `io::cancel_token` (by value): the server's stop for the connection
//     (`http::request::stop()`), for what a coroutine handler awaits;
//   - `web::cause` (by value; cause.hpp): the event log's operation the request is, from
//     the router's web::cause_source state when it has one, else none (id 0);
//   - path captures, in the pattern's order: an unsigned or signed integer, `bool`,
//     `std::string_view`, or a type with `from_text` (below). A catch-all `{name...}` binds
//     a `std::string_view`;
//   - `web::query<"name", T, default>` and `web::required_query<"name", T>`;
//   - `web::field<"name">`: a header field of the request;
//   - `const T&`, where a web::filter of the route's group passes a T (filters.hpp);
//   - a body parameter: a type an adapter reads from the request body (`body_parameter`,
//     below: with `<vtr/web/json.hpp>`, a JSON-described type), `web::body_bytes` (the whole
//     body, in the request's arena), or `web::body_reader&` (a coroutine handler's reader
//     for the body as it arrives; request_body.hpp), at most one per handler, and only on a POST,
//     PUT or PATCH route (both compile errors). A described type is bound by value or
//     `const T&`; `web::body_bytes` by value or `const web::body_bytes&`; a coroutine
//     handler takes described and whole bodies by value.
//
// A capture's syntax is checked while matching (an integer is digits, a bool "true" or
// "false", text non-empty), so a segment without it matches no route (404). Once the
// route is chosen each capture converts: an integer that overflows its type, a from_text
// that refuses, or an invalid escape is 400; a decoded value the arena cannot hold is
// 500. A `std::string_view` is percent-decoded (RFC 3986 2.1): borrowed from the request
// when it has no escape, else decoded into the request's arena. Either way it is valid
// for the request's life; a handler that keeps a value longer copies it.
//
// What decoded text may hold (decision 0100 item 10). By default a text capture, a
// catch-all and a text query value never hold a control byte (0x00 to 0x1F, 0x7F, from
// "%00" and the like); a text capture never holds a '/' (from "%2F") and is never "." or
// ".." (raw, or from "%2E"); a catch-all's segments are never "." or "..", and its '/' are
// exactly the path's (it refuses "%2F"); a catch-all never begins with '/' nor holds "//"
// (an empty segment before a '/': only its last may be empty); neither holds a '\' (raw,
// or from "%5C": a separator to Windows-style joins). A capture or catch-all that would is
// 400; a query value that would hold a control byte does not convert (the default, or 400
// when required). So a handler may join a capture or catch-all onto a directory, by a join
// that splits on '/' or on '\' or that takes a leading separator for the root, without
// climbing out of it.
// "Text" here is a `std::string_view` or a `from_text` type; a `from_text` type that
// declares `static constexpr bool any_bytes = true` (`takes_any_bytes`) is handed the
// decoded bytes whatever they are, and its from_text decides. A catch-all binds only a
// `std::string_view`, so it is always checked.
#pragma once

#include <concepts>
#include <cstdint>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/arena/arena.hpp>
#include <vtr/web/cause.hpp>
#include <vtr/web/detail/pattern.hpp>

namespace vtr::web {

struct body_bytes; // request_body.hpp
class body_reader; // request_body.hpp

// The request's arena as a handler binds it (`web::arena&`): the request's alloc::arena
// itself (decision 0114 item 4). A handler allocates from it, and may mark() and rewind()
// to a position it took; what it holds lives until the request ends. A handler does not
// release(), reset() or adopt() it: the request's decoded parameters, and a coroutine
// handler's frame, are in it.
using arena = alloc::arena;

// A type a capture or query parameter converts to through `T::from_text(text)`: the
// decoded text, or std::nullopt (400) when it is not a T. Its matching syntax is a text
// capture's (any non-empty segment).
template <class T>
concept from_text = requires(std::string_view text) {
  { T::from_text(text) } noexcept -> std::same_as<std::optional<T>>;
};

namespace detail {
// A type that a request's text gives a value of, in a path or a query: an integer, bool,
// text, or a from_text type. What a web::filter passes is none (filters.hpp).
template <class U>
constexpr bool capture_type =
    std::is_integral_v<U> || std::same_as<U, std::string_view> || from_text<U>;
} // namespace detail

// A handler parameter type read from the request body. An adapter component specializes
// it for its types (`vtr::web-json`'s `<vtr/web/json.hpp>`) with `enabled` true and
//   static std::uint16_t read(const http::request& rq, http::response& rs, T& out);
// noexcept unless T's own code may throw (what it throws goes where a handler's exception
// goes), which returns 0 when `out` was read, else the status to answer: a plain status, which
// the router answers as its own refusals (its reason phrase as the body), or one with
// `body_answered` set when `read` wrote the response itself (the router then only counts
// it). After a refusal the router rewinds the request's arena to before the binding. A
// program that includes no adapter has no body parameter and none of this code. `rq.body`
// holds the whole body: a router with a whole-body route pulls it into the request's arena
// first (router.hpp). A `web::body_reader&` parameter reads the body as it arrives instead
// (request_body.hpp); the `http::request` a handler binds has an empty body either way.
template <class T>
struct body_parameter {
  static constexpr bool enabled = false;
};
// Set in body_parameter::read's status when it wrote the response (its body and fields).
inline constexpr std::uint16_t body_answered = 0x8000;

// A from_text type that opts out of the default refusals of decoded text (the header
// comment): its from_text sees control bytes, a capture's '/' and "." or "..".
template <class T>
concept takes_any_bytes = from_text<T> && requires { requires T::any_bytes; };

// A query parameter's default as a template argument: a number, `true` or `false`, or a
// string literal of at most max_text characters.
struct query_default {
  static constexpr std::size_t max_text = 63;
  char text[max_text + 1]{};
  std::size_t length = 0;
  long long number = 0;
  consteval query_default() noexcept = default;
  consteval query_default(long long value) noexcept
      : number(value) {} // NOLINT(google-explicit-constructor)
  template <std::size_t N>
  consteval query_default(const char (&literal)[N]) noexcept // NOLINT(google-explicit-constructor)
      : length(N - 1) {
    static_assert(N - 1 <= max_text, "web::query: a text default has at most 63 characters");
    for (std::size_t i = 0; i < N; ++i)
      text[i] = literal[i];
  }
};

// The query parameter `Name` (the name compared as it decodes), percent-decoded with '+' as
// a space and converted as a capture is. `value` is the default (`Default`, or T{}) when the
// parameter is absent, has no '=', or does not convert; `present` says whether it was there
// and converted. One sent twice answers 400 and the handler is not called, as with `field`. A
// text default is a string literal: `web::query<"sort", std::string_view, "name">`.
template <fixed_string Name, class T, query_default Default = query_default{}>
struct query {
  static_assert(!Name.view().empty(), "web::query: a parameter has a name");
  static_assert(detail::capture_type<T>,
                "web::query: it reads an integer, a bool, a std::string_view, or a type with a "
                "noexcept from_text that returns a std::optional of it");
  static_assert(Default.length == 0 || std::same_as<T, std::string_view>,
                "web::query: a text default is for a std::string_view");
  static_assert(
      [] {
        if constexpr (std::same_as<T, bool>)
          return Default.number == 0 || Default.number == 1;
        else if constexpr (std::is_integral_v<T>)
          return std::in_range<T>(Default.number);
        else
          return Default.number == 0;
      }(),
      "web::query: the default is outside the parameter's type");
  static constexpr bool is_web_query = true;
  static constexpr bool required = false;
  static constexpr std::string_view name = Name.view();
  using value_type = T;
  static constexpr T fallback() noexcept {
    if constexpr (std::same_as<T, std::string_view>)
      return {Default.text, Default.length};
    else if constexpr (std::same_as<T, bool>)
      return Default.number != 0;
    else if constexpr (std::is_integral_v<T>)
      return static_cast<T>(Default.number);
    else
      return T{};
  }
  T value = fallback();
  bool present = false;
};

// As query, but a parameter that is absent, has no '=', or does not convert answers 400
// and the handler is not called.
template <fixed_string Name, class T>
struct required_query {
  static_assert(!Name.view().empty(), "web::required_query: a parameter has a name");
  static_assert(detail::capture_type<T>,
                "web::required_query: it reads an integer, a bool, a std::string_view, or a type "
                "with a noexcept from_text that returns a std::optional of it");
  static constexpr bool is_web_query = true;
  static constexpr bool required = true;
  static constexpr std::string_view name = Name.view();
  using value_type = T;
  T value{};
};

// The request's header field `Name` ("authorization": in lower case, compared without
// case): `value` as it was sent, a view that lives as long as the request, and `present`,
// whether it was there at all. One sent twice answers 400 and the handler is not called: of
// two credentials, nobody should have to guess which one counts.
template <fixed_string Name>
struct field {
  static_assert(detail::is_lower_token(Name.view()),
                "web::field: a field's name is a token in lower case");
  static_assert(Name.view() != "host",
                "web::field: the host is http::request_head's own member, take const "
                "http::request&");
  static constexpr bool is_web_field = true;
  static constexpr std::string_view name = Name.view();
  std::string_view value{};
  bool present = false;
};

} // namespace vtr::web

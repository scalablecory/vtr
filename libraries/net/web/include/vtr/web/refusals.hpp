// How an API answers what it refuses: once, for every refusal, in the form of its other answers.
//
//   struct trouble {
//     std::string_view error;
//     static constexpr auto json = vtr::json::fields("error", &trouble::error);
//   };
//   struct shop_refusals {
//     trouble answer_refusal(const web::refused& why) const noexcept {
//       if (!why.word.empty())
//         return {why.word};
//       return {why.status == 404 ? "not_found" : why.status == 401 ? "not_signed_in" : "refused"};
//     }
//   };
//
// It is a state object like any other, given to the router or to web::serve. Without one each
// refusal has a line of text for its body, the reason phrase of its status.
//
// It is asked for the body of each answer of 400 to 599 that no handler wrote:
//   - what the router refuses (no such path, a method that the path has not, a path, a query or
//     a body that cannot be read);
//   - what a handler or a filter refuses by its result (web::not_found(), web::unauthorized), with
//     the outcome's word if it has one: web::status_of<409, "not_available">;
//   - a handler that threw, where the state has no web::error_handler, or one that wrote no body;
//   - what an HTTP/1.1 server refuses before the router sees it (a request that cannot be read or
//     is too long or too slow, no room for another one).
// A handler that has the http::response& and writes it is not asked about, whatever its status,
// nor is a result whose body_writer writes a body with such a status.
//
// What it returns is written as a handler's result is: text, or a type of web's adapters, which
// <vtr/web/json.hpp> makes of a described struct. It may be a web::with_status, to answer with
// another status. The fields of the answer are the library's and stay: WWW-Authenticate of a
// 401, Allow of a 405, Retry-After of a 503. An answer to HEAD has no body. What web-json says
// about a body that it cannot read (which member, and why) is not in the answer then.
//
// It is const, and may be asked by many connections at once, and in the middle of a failure: it
// does no more than choose words.
#pragma once

#include <concepts>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/http/parser.hpp>

namespace vtr::web {

// What is refused.
struct refused {
  std::uint16_t status; // what the answer has: 400 to 599
  // The outcome's own, web::status_of<409, "not_available">; empty for one without, and for what
  // the library refuses. It lives as long as the program.
  std::string_view word;
  // What the library says of it, for a person who looks for the cause ("request head timeout"),
  // where it knows more than the status does; else empty. It lives as long as the call.
  std::string_view text;
  // The request's; null for one that could not be read, or was not, and after a handler that took
  // the request's arena. It lives as long as the call.
  const http::request_head* head = nullptr;
};

// An answer with another status than the refusal had: web::with_status{400, trouble{"bad_request"}}
// in place of a 422. One that is not 400 to 599 changes nothing. Nor does a 401, 405, 407 or 426
// in place of another: such an answer must have a field, as Allow, which this one lacks.
template <class T>
struct with_status {
  std::uint16_t status;
  T value;
};
template <class T>
with_status(int, T) -> with_status<T>;

// What answers refusals (the header comment).
template <class H>
concept refusal_handler = requires(const H& handler, const refused& why) {
  { handler.answer_refusal(why) } noexcept;
  requires !std::is_void_v<decltype(handler.answer_refusal(why))>;
};

namespace detail {
// Whether H means to be one, and is none.
template <class H>
concept refusal_handler_in_vain = requires { &H::answer_refusal; } && !refusal_handler<H>;
} // namespace detail

} // namespace vtr::web

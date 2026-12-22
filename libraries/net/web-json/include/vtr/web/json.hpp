// JSON in and out of `web`'s handlers (decision 0108 items 1 to 7): including this header
// makes a JSON-described type (`vtr/json/fields.hpp`, decision 0110) a handler result and
// a handler parameter. A program that does not include it links no JSON code.
//
//   struct item {
//     std::optional<std::uint32_t> id;
//     vtr::json::bounded<char, 32> name;
//     static constexpr auto json = vtr::json::fields("id", &item::id, "name", &item::name);
//   };
//   web::result<item, web::not_found_t> find(store& db, std::uint32_t id);   // GET
//   web::created_with<item> add(store& db, item posted);                     // POST
//
// Results: a described `T`, or a `std::span<const T>` (a JSON array), answers 200 with
// `Content-Type: application/json`, written by `json::write` straight into the response's
// buffer with no copy of the document, and on into further buffers past it
// (http::response::write); inside `web::result` and `web::created` as any result is. A body
// for which no further buffer is left (out of memory), or that holds a NaN, an infinity or
// a string that is not UTF-8, is a 500 with no body (the last the application's to fix).
//
// Parameters: a described `T` (by value or `const T&`; at most one, on POST, PUT or PATCH:
// bind.hpp) is read from the request body by `json::read` (bind.hpp says what it accepts),
// its escaped strings decoded into the request's arena; the router has pulled the whole
// body into that arena first. The refusals are values, as a peer sends them (decision
// 0096 item 4), and the handler is not called:
//   - 415 when Content-Type is absent, is not `application/json` or `<type>/<x>+json`, or
//     has a `charset` other than `utf-8`; and when Content-Encoding names a coding other
//     than `identity` (RFC 9110 8.4, 15.5.16: no coding is decoded here), answered with
//     `Accept-Encoding: identity`;
//   - 413 when the arena cannot hold the decoded strings (a body over the server's
//     `max_body` is the server's own 413; one over the route's `web::json_limit<N>`, or
//     one the arena cannot hold, the router's);
//   - 400 for anything else `json::read` refuses, answered as an RFC 9457 problem
//     (`application/problem+json`: `title`, `status`, `detail` from `json::describe`, and
//     the extension member `pointer`, the RFC 6901 JSON Pointer of the first bad member).
// The router rewinds the arena to before the binding after a refusal.
#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/http/server.hpp>
#include <vtr/json/bind.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web {

// The response body as a JSON writer's sink: each write appends to the response's body
// (`rs`, which must outlive the sink), all or nothing.
struct response_sink {
  http::response* rs;
  bool write(std::string_view bytes) noexcept { return bytes.empty() || rs->write(bytes); }
};

namespace json_detail {

// Whether a Content-Type value names JSON in UTF-8 (the header comment's 415 rule; RFC
// 9110 8.3.1: type, subtype and parameter names compared without case, a parameter value
// quoted or not).
[[nodiscard]] bool is_json_media_type(std::string_view content_type) noexcept;

// Whether `fields` (a request's) name a content coding other than `identity`: any
// Content-Encoding field holding a list element (RFC 9110 5.6.1) that is not `identity`
// (compared without case, RFC 9110 8.4.1). Empty elements are skipped.
[[nodiscard]] bool has_content_coding(std::span<const http::field> fields) noexcept;

// Answers 415 for a body with a content coding (RFC 9110 15.5.16): its reason phrase, and
// `Accept-Encoding: identity`, the codings a request may use (RFC 9110 12.5.3).
void write_coded(http::response& rs) noexcept;

// Answers a body json::read refused with `failure` as the 400 problem (the header
// comment); a plain 400 when no buffer is left for the problem.
void write_problem(http::response& rs, const vtr::json::read_failure& failure) noexcept;

// Answers 413 with its reason phrase (written here: the router's own table has none, so a
// program without this adapter carries no such phrase).
void write_too_large(http::response& rs) noexcept;

// Answers 500 with no body: no buffer was left for the JSON result, or it held a NaN, an
// infinity or a string that is not UTF-8 (the writer's refusals).
void write_failed(http::response& rs) noexcept;

// The writer of every result up to the default writer's 64 levels: one type, so a program
// with results of several depths instantiates the writer once (its state is the same size
// for any depth up to 64).
template <std::size_t Depth>
using response_writer =
    vtr::json::basic_writer<response_sink,
                            vtr::json::writer_options{
                                .max_depth = Depth <= vtr::json::writer_options{}.max_depth
                                                 ? vtr::json::writer_options{}.max_depth
                                                 : Depth}>;

// Answers 200 `application/json` when `out` wrote a whole text, else the 500 (write_failed).
template <class Writer>
void finish_body(http::response& rs, const Writer& out) noexcept {
  if (out.complete())
    rs.content_type = "application/json";
  else
    write_failed(rs);
}

// Writes `value` as the response's JSON body (the header comment's results).
template <class V>
void write_body(http::response& rs, const V& value) noexcept {
  response_writer<vtr::json::depth<V>> out{response_sink{&rs}};
  vtr::json::write(out, value);
  finish_body(rs, out);
}

} // namespace json_detail

// A described type as a handler parameter, read from the body (the header comment).
template <class T>
  requires vtr::json::described<T> && vtr::json::readable<T>
struct body_parameter<T> {
  static constexpr bool enabled = true;
  static std::uint16_t read(const http::request& rq, http::response& rs, T& out) noexcept {
    if (!json_detail::is_json_media_type(rq.head.find("content-type")))
      return 415;
    if (json_detail::has_content_coding(rq.head.all_fields())) {
      json_detail::write_coded(rs);
      return 415 | body_answered;
    }
    alloc::arena& strings = rq.arena();
    const std::string_view text(reinterpret_cast<const char*>(rq.body.data()), rq.body.size());
    auto got = vtr::json::read<T>(text, strings);
    if (got.has_value()) {
      out = static_cast<T&&>(*got);
      return 0;
    }
    if (got.error().code == vtr::json::error::overflow) { // the arena is full
      json_detail::write_too_large(rs);
      return 413 | body_answered;
    }
    json_detail::write_problem(rs, got.error());
    return 400 | body_answered;
  }
};

// A described type as a handler result: 200, application/json.
template <class R>
  requires vtr::json::described<R> && vtr::json::writable<R>
struct body_writer<R> {
  static constexpr bool enabled = true;
  static void write(http::response& rs, const R& value) noexcept {
    json_detail::write_body(rs, value);
  }
};

// A span of described types as a handler result: a JSON array.
template <class T>
  requires vtr::json::described<T> && vtr::json::writable<T>
struct body_writer<std::span<const T>> {
  static constexpr bool enabled = true;
  static void write(http::response& rs, std::span<const T> value) noexcept {
    json_detail::write_body(rs, value);
  }
};

} // namespace vtr::web

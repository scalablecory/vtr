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
// Results: a described `T`, or a list of them (a `std::vector`, a `json::bounded`, a
// `std::span<const T>` of what the program keeps, or any class that can be gone through and
// makes each T then; a JSON array), either of which may be one that can only be moved, answers
// 200 with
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
//   - 413 when the arena cannot hold the decoded strings or a span's elements (a body over the
//     server's `max_body` is the server's own 413; one over the route's `web::json_limit<N>`, or
//     one the arena cannot hold, the router's);
//   - 400 for anything else `json::read` refuses, answered as an RFC 9457 problem
//     (`application/problem+json`: `title`, `status`, `detail` from `json::describe`, and
//     the extension member `pointer`, the RFC 6901 JSON Pointer of the first bad member). A text
//     that is none of an enumeration's names has them in the extension member `names`;
//   - 422 when the type has a `std::optional<web::problem> check() const` and it finds one: a
//     problem as for the 400, with the check's `detail` and `pointer`. So no handler sees a
//     value that its type does not allow. A member's check() is asked by the body's own, and
//     a body that has none beside it, or one of another form, does not compile;
//   - 503 when a container of the type (`std::vector`, `std::string`, ...) got no memory from
//     the heap. A body can make a container take more bytes than it has itself:
//     `json::most_memory<T>(limit)` says how many, and `json::at_most` limits a member.
// The router rewinds the arena to before the binding after a refusal. What the type's own
// functions throw, and `check()`, goes where a handler's exception goes.
//
// For a list that is only looked at, `std::span<const T>` has its elements in the request's
// arena, as `std::string_view` has its text there; both go with the request. `std::vector` and
// `std::string` are for what is kept.
#pragma once

#include <concepts>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/http/server.hpp>
#include <vtr/json/bind.hpp>
#include <vtr/json/members.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web {

// The response body as a JSON writer's sink: each write appends to the response's body
// (`rs`, which must outlive the sink), all or nothing.
struct response_sink {
  http::response* rs;
  bool write(std::string_view bytes) noexcept { return bytes.empty() || rs->write(bytes); }
};

// What a type's `check()` found: a text for the client, which names no other client's data, and
// the JSON Pointer (RFC 6901) of the member it is about, "" for the whole body. Both are
// written before the value goes, so they may be views into it; a text made in check() may not.
struct problem {
  std::string_view detail;
  std::string_view pointer;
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
void write_problem(http::response& rs, const vtr::json::named_read_failure& failure) noexcept;

// Answers a body that its type's check() refused as the 422 problem, in the same form.
void write_unprocessable(http::response& rs, const problem& wrong) noexcept;

// Answers 503 with its reason phrase: the heap had no room for a container of the body.
void write_no_memory(http::response& rs) noexcept;

// A check() that can be asked.
template <class T>
concept asks = requires(const T& value) {
  { value.check() } -> std::same_as<std::optional<problem>>;
};

// One member of this name that can be reached, of whatever form.
template <class T>
concept names_check = requires { &T::check; };

// Whether a type inside of T, a member's or a list's element, has a check() that can be asked.
template <class T>
consteval bool asks_inside() {
  if constexpr (vtr::json::described<T>)
    return std::apply(
        [](const auto&... f) {
          return ((asks<typename std::remove_cvref_t<decltype(f)>::member_type> ||
                   asks_inside<typename std::remove_cvref_t<decltype(f)>::member_type>()) ||
                  ... || false);
        },
        vtr::json::description_of<T>().items);
  else if constexpr (requires { typename T::mapped_type; })
    return asks<typename T::mapped_type> || asks_inside<typename T::mapped_type>();
  else if constexpr (requires { typename T::value_type; })
    return asks<typename T::value_type> || asks_inside<typename T::value_type>();
  else
    return false;
}

// A type whose own check() is asked before the handler is (the header comment). A check() of
// another form, or one of a member, would be passed over in silence, so neither compiles.
template <class T>
constexpr bool has_check() noexcept {
  static_assert(asks<T> || !names_check<T>,
                "web: a body's check() has to be const, take nothing and return "
                "std::optional<web::problem>, or it would not be asked");
  static_assert(asks<T> || !asks_inside<T>(),
                "web: only the body's own check() is asked, and a member of this one has a "
                "check(): give the body one that asks it");
  return asks<T>;
}
template <class T>
concept checked = has_check<T>();

// Whether reading a `T` from a body and checking it never throws.
template <class T>
consteval bool binds_without_throw() noexcept {
  if constexpr (checked<T>)
    return vtr::json::reads_without_throw<T> && noexcept(std::declval<const T&>().check());
  else
    return vtr::json::reads_without_throw<T>;
}

// A list, not a view, of described elements; what it gives when gone through may be made then.
template <class R>
concept owning_list =
    !vtr::json::described<R> && !requires { typename R::element_type; } && requires(const R& list) {
      requires vtr::json::described<std::remove_cvref_t<decltype(*list.begin())>>;
      list.size();
    };

// Answers 413 with its reason phrase (written here so the adapter does not depend on the
// router's response writing for it).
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
  static std::uint16_t read(const http::request& rq, http::response& rs,
                            T& out) noexcept(json_detail::binds_without_throw<T>()) {
    if (!json_detail::is_json_media_type(rq.head.find("content-type")))
      return 415;
    if (json_detail::has_content_coding(rq.head.all_fields())) {
      json_detail::write_coded(rs);
      return 415 | body_answered;
    }
    if constexpr (vtr::json::reads_without_throw<T>) {
      return bind(rq, rs, out);
    } else {
      try {
        return bind(rq, rs, out);
      } catch (const std::bad_alloc&) { // exhaustion is answered, not waited out (0124)
        json_detail::write_no_memory(rs);
        return 503 | body_answered;
      }
    }
  }

private:
  static std::uint16_t bind(const http::request& rq, http::response& rs,
                            T& out) noexcept(json_detail::binds_without_throw<T>()) {
    alloc::arena& strings = rq.arena();
    const std::string_view text(reinterpret_cast<const char*>(rq.body.data()), rq.body.size());
    auto got = vtr::json::read<T>(text, strings);
    if (got.has_value()) {
      if constexpr (json_detail::checked<T>) {
        const T& value = *got;
        if (const std::optional<problem> wrong = value.check()) {
          json_detail::write_unprocessable(rs, *wrong);
          return 422 | body_answered;
        }
      }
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

// A list that owns its described elements as a handler result, a JSON array: a
// `std::vector<T>`, a `json::bounded<T, N>`, a `std::array<T, N>`, a database's rows.
template <class R>
  requires json_detail::owning_list<R> && vtr::json::writable<R>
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

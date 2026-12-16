// Binding a chosen route's parameters and calling its handler (bind.hpp says what binds to
// what), then writing what it returned (results.hpp). Plain code: the handler is called
// once, from here, with no try; what it throws goes to the server's handler boundary.
#pragma once

#include <concepts>
#include <cstdint>
#include <limits>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/allocators/arena_ref.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/http/server.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/detail/handler.hpp>
#include <vtr/web/detail/heads.hpp>
#include <vtr/web/detail/respond.hpp>
#include <vtr/web/handler_task.hpp>
#include <vtr/web/results.hpp>

namespace vtr::web::detail {

enum class param_kind : std::uint8_t {
  state,
  arena,
  request,
  response,
  capture,
  query,
  stop,
  body
};

template <class A, class... State>
consteval param_kind classify() noexcept {
  using U = std::remove_cvref_t<A>;
  constexpr bool mutable_ref =
      std::is_lvalue_reference_v<A> && !std::is_const_v<std::remove_reference_t<A>>;
  if constexpr (is_capture_param<A>)
    return param_kind::capture;
  else if constexpr (web_query<U> && !mutable_ref)
    return param_kind::query;
  else if constexpr (std::same_as<U, alloc::arena_handle> && mutable_ref)
    return param_kind::arena;
  else if constexpr (std::same_as<A, const http::request&>)
    return param_kind::request;
  else if constexpr (std::same_as<A, http::response&>)
    return param_kind::response;
  else if constexpr (std::same_as<A, io::cancel_token>)
    return param_kind::stop;
  else if constexpr ((std::derived_from<U, http::request> && !std::same_as<U, http::request>) ||
                     (std::derived_from<U, http::response> && !std::same_as<U, http::response>)) {
    // Decision 0108 item 13: one table serves every version, so a handler takes the
    // version-neutral types; the request's version stays readable as data.
    static_assert(sizeof(A) == 0,
                  "web: a handler names no HTTP version: it takes const http::request& and "
                  "http::response&, not a version's own type (http2::response, ...)");
    return param_kind::state;
  } else if constexpr ((std::same_as<U, State> || ...) && std::is_lvalue_reference_v<A>) {
    static_assert(((std::same_as<U, State> ? 1 : 0) + ...) == 1,
                  "web::router: two state objects of one type");
    return param_kind::state;
  } else if constexpr (body_parameter<U>::enabled &&
                       (std::same_as<A, U> || std::same_as<A, const U&>)) {
    return param_kind::body;
  } else {
    static_assert(sizeof(A) == 0, "web: a handler parameter binds a state (S&), web::arena&, const "
                                  "http::request&, http::response&, io::cancel_token, a capture, "
                                  "a web::query or a body type (<vtr/web/json.hpp>)");
    return param_kind::state;
  }
}

// Whether a handler's parameters (a std::tuple) may hold a body parameter: the router then
// looks for body_answered in the binding's status.
template <class Args>
struct reads_body : std::false_type {};
template <class... A>
struct reads_body<std::tuple<A...>>
    : std::bool_constant<(body_parameter<std::remove_cvref_t<A>>::enabled || ...)> {};

// The index of the state object of type U among S....
template <class U, class... S>
consteval std::size_t state_index() noexcept {
  static_assert(((std::same_as<U, S> ? 1 : 0) + ... + 0) == 1,
                "web::router: a member-function handler needs one state object of its class");
  constexpr bool same[] = {std::same_as<U, S>..., false};
  std::size_t i = 0;
  while (!same[i])
    ++i;
  return i;
}

// What a failed binding answers: 0 when it bound.
using bind_status = std::uint16_t;
inline constexpr bind_status bound = 0, bad_input = 400, no_room = 500;

// The decoded text of `raw`: borrowed when it has no escape, else in the arena.
inline bind_status decode_text(std::string_view raw, alloc::arena_ref arena, uri::plus mode,
                               std::string_view& out) noexcept {
  const auto d = uri::decode(raw, arena, mode);
  if (d.has_value()) {
    out = *d;
    return bound;
  }
  return d.error() == uri::outcome::no_room ? no_room : bad_input;
}

// Decimal text to an integer (`charconv::to_integer`: a '-' for a signed type, then
// digits, nothing else): false when the text is empty, holds another character, or
// overflows U. A character type is not a number capture.
template <charconv::integer U>
constexpr bool parse_integer(std::string_view text, U& out) noexcept {
  const auto value = charconv::to_integer<U>(text);
  if (value.has_value())
    out = *value;
  return value.has_value();
}

// Converts decoded text to U: 400 when it does not convert. Captures of an integer or bool
// kind reach this only with their syntax checked (digits, "true", "false").
template <class U>
bind_status convert(std::string_view text, U& out) noexcept {
  if constexpr (std::same_as<U, std::string_view>) {
    out = text;
    return bound;
  } else if constexpr (std::same_as<U, bool>) {
    if (text != "true" && text != "false")
      return bad_input;
    out = text == "true";
    return bound;
  } else if constexpr (std::is_integral_v<U>) {
    return parse_integer(text, out) ? bound : bad_input;
  } else {
    std::optional<U> v = U::from_text(text);
    if (!v.has_value())
      return bad_input;
    out = *v;
    return bound;
  }
}

// Whether decoded text holds a control byte (0x00 to 0x1F, 0x7F): bind.hpp's default
// refusal, which only an escape can produce in a target the server checked (router.hpp).
inline bool has_control(std::string_view text) noexcept {
  for (const char c : text)
    if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f)
      return true;
  return false;
}

inline bool is_dot_segment(std::string_view seg) noexcept { return seg == "." || seg == ".."; }

// Whether `path`, joined onto a directory, could name something outside it (bind.hpp): a
// segment (split on '/') that is "." or "..", an empty segment before a '/' (a leading '/'
// or a "//": a join may take what follows for an absolute path), or a '\' (a separator
// where joins treat it as one). An empty last segment (a trailing '/') is a directory's.
inline bool leaves_directory(std::string_view path) noexcept {
  for (;;) {
    const std::size_t slash = path.find('/');
    const std::string_view seg = path.substr(0, slash);
    if (is_dot_segment(seg) || seg.find('\\') != std::string_view::npos)
      return true;
    if (slash == std::string_view::npos)
      return false;
    if (seg.empty())
      return true;
    path.remove_prefix(slash + 1);
  }
}

// Whether a bound type of text gets bind.hpp's default refusals (every one but a from_text
// that takes any bytes).
template <class U>
inline constexpr bool checks_text = !takes_any_bytes<U>;

// A capture's value from its raw segment: integers and booleans convert as they are (their
// syntax holds no escape); text decodes first, unless the path holds no '%' (`escaped`),
// and is refused (400) when it is "." or "..", holds a '\' (raw or decoded), or decoded to
// hold a '/' or a control byte.
template <class U>
bind_status bind_capture(std::string_view raw, bool escaped, alloc::arena_ref arena,
                         U& out) noexcept {
  if constexpr (std::is_integral_v<U>) {
    return convert(raw, out);
  } else {
    std::string_view text = raw;
    if (escaped)
      if (const bind_status st = decode_text(raw, arena, uri::plus::literal, text); st != bound)
        return st;
    if constexpr (checks_text<U>)
      if (is_dot_segment(text) || text.find('\\') != std::string_view::npos ||
          (escaped && (text.find('/') != std::string_view::npos || has_control(text))))
        return bad_input;
    return convert(text, out);
  }
}

// A catch-all's value: its raw text decoded (unless the path holds no '%'). Refused (400):
// an encoded '/', so that the '/' in the decoded text are exactly the path's separators;
// text that could leave a directory it is joined onto (leaves_directory: a dot segment,
// raw or decoded from "%2E", an empty segment before a '/', a '\' raw or from "%5C"); a
// decoded control byte.
inline bind_status bind_rest(std::string_view raw, bool escaped, alloc::arena_ref arena,
                             std::string_view& out) noexcept {
  if (!escaped) {
    out = raw;
    return leaves_directory(raw) ? bad_input : bound;
  }
  for (std::size_t i = 0; i + 2 < raw.size(); ++i)
    if (raw[i] == '%' && raw[i + 1] == '2' && (raw[i + 2] == 'F' || raw[i + 2] == 'f'))
      return bad_input;
  if (const bind_status st = decode_text(raw, arena, uri::plus::literal, out); st != bound)
    return st;
  return leaves_directory(out) || has_control(out) ? bad_input : bound;
}

// A web::query or web::required_query from the query string.
template <class Q>
bind_status bind_query(std::string_view query, alloc::arena_ref arena, Q& out) noexcept {
  using U = typename Q::value_type;
  const auto found = uri::query_params(query).find(Q::name);
  if (!found.has_value() || !found->has_value)
    return Q::required ? bad_input : bound;
  std::string_view text;
  if (const bind_status st = decode_text(found->value, arena, uri::plus::space, text); st != bound)
    return st == no_room || Q::required ? st : bound;
  U value{};
  bool refused = false;
  if constexpr (!std::is_integral_v<U> && checks_text<U>)
    refused = has_control(text); // does not convert (bind.hpp)
  if (refused || convert(text, value) != bound)
    return Q::required ? bad_input : bound;
  out.value = value;
  if constexpr (!Q::required)
    out.present = true;
  return bound;
}

template <class T>
struct is_result : std::false_type {};
template <class T, class... E>
struct is_result<result<T, E...>> : std::true_type {};

// Whether a web::result declares unavailable_t.
template <class R>
struct retries : std::false_type {};
template <class T, class... E>
struct retries<result<T, E...>> : std::bool_constant<(std::same_as<E, unavailable_t> || ...)> {};

template <class T>
struct is_created_with : std::false_type {};
template <class T>
struct is_created_with<created_with<T>> : std::true_type {};

template <class R>
void write_value(http::response& rs, const R& value) noexcept {
  if constexpr (std::is_convertible_v<const R&, std::string_view>) {
    write_text(rs, std::string_view(value));
  } else if constexpr (body_writer<R>::enabled) {
    body_writer<R>::write(rs, value);
  } else if constexpr (is_created_with<R>::value) {
    write_value(rs, value.value);
    if (rs.status == 200) { // not a 500 for a body that did not fit
      rs.status = 201;
      if (!value.location.empty())
        (void)rs.add_field("Location", value.location); // no room: the 201 stands without it
    }
  } else {
    static_assert(sizeof(R) == 0, "web: a handler returns text, a web::status, a web::result, "
                                  "web::created or a body type (<vtr/web/json.hpp>)");
  }
}

// Writes what a handler returned.
template <class R>
void write_outcome(http::response& rs, const R& r) noexcept {
  if constexpr (std::same_as<R, status>) {
    write_status(rs, r.code);
  } else if constexpr (is_status_of<R>::value) {
    write_status(rs, R::code);
  } else if constexpr (std::same_as<R, unavailable_t>) {
    write_unavailable(rs, r.retry_after_s);
  } else if constexpr (is_result<R>::value) {
    if (r.has_value()) {
      write_value(rs, *r);
      return;
    }
    // Only a result that declares unavailable_t calls write_unavailable, at -O0 too.
    if constexpr (retries<R>::value)
      if (const auto u = r.unavailable()) {
        write_unavailable(rs, u->retry_after_s);
        return;
      }
    write_status(rs, r.code());
  } else {
    write_value(rs, r);
  }
}

// Writes what a handler returned, then uses the prepared head of the status written when
// `Heads` (the router's statuses, heads.hpp; none for a handler that binds the response,
// which may set its own fields) holds it and the content type is the default (a body
// type's writer sets its own).
template <class Heads, class R>
void write_result(http::response& rs, const R& r) noexcept {
  write_outcome(rs, r);
  if constexpr (!std::same_as<Heads, codes<>>) {
    if constexpr (may_set_type<R>::value)
      if (rs.content_type != http::default_content_type())
        return;
    use_text_head(rs, head_table<Heads>::views);
  }
}

// An arena_handle where the handler binds one, nothing otherwise.
struct no_arena {
  explicit no_arena(alloc::arena_ref) noexcept {}
};

// Where a table without coroutine routes would put a started handler: never used.
struct no_pending {};

// An awaited_response's finish for a handler_task<T>: rethrows what the body let escape
// (its route recorded first), else writes the result as a plain handler's is (`Heads`: as
// write_result's).
template <class T, class Heads>
void finish_route(awaited_response& a) {
  auto& p = std::coroutine_handle<handler_promise<T>>::from_address(a.frame().address()).promise();
  if (p.failure) [[unlikely]] {
    a.failed();
    std::rethrow_exception(std::exchange(p.failure, nullptr));
  }
  if constexpr (!std::is_void_v<T>) {
    VTR_ASSERT(p.has_value);
    write_result<Heads>(a.response(), p.value);
  }
}

// The pattern position of each of route `Placed`'s captures, in order.
template <class Placed>
consteval auto capture_depths() {
  constexpr auto& pat = Placed::info.pat;
  struct out_t {
    std::uint8_t at[pat.captures == 0 ? 1 : pat.captures]{};
  } out{};
  std::size_t k = 0;
  for (std::uint8_t d = 0; d < pat.count; ++d)
    if (pat.segs[d].kind != seg_kind::literal)
      out.at[k++] = d;
  return out;
}

// Whether a handler of route `Placed` with `Bodies` body parameters reads the body; more
// than one, or one on a route other than POST, PUT or PATCH, does not compile.
template <class Placed, std::size_t Bodies>
consteval bool takes_body() {
  static_assert(Bodies <= 1, "web: a handler reads the request body into one parameter");
  static_assert(Bodies == 0 || Placed::method == "POST" || Placed::method == "PUT" ||
                    Placed::method == "PATCH",
                "web: a body parameter is for a POST, PUT or PATCH route");
  return Bodies != 0;
}

// Binds route `Placed`'s parameters from the matched segments and calls its handler on
// `states`. A plain handler runs here and the response is written from what it returns.
// A coroutine handler's task is built after the binding (its frame in the arena, after
// the decoded values) and given to `started`, not run: the server awaits it. Returns the
// binding's status: 0 when the handler was called or its task built, else 400 or 500
// (the handler not called, the arena rewound to before the binding; 500 too when the
// arena cannot hold the task's frame or arena handle), or a body_parameter's status (415,
// 413, or 400 with `body_answered` when it wrote its own response). `Heads`: the statuses
// whose prepared heads the router has (heads.hpp's codes).
template <class Placed, class Heads, class Out, class State, class... S>
bind_status invoke(Out& started, const State& m, const http::request& rq, http::response& rs,
                   std::string_view query, S&... states) {
  using traits = typename Placed::traits;
  using args = typename traits::args;
  using R = typename traits::result;
  static constexpr bool coroutine = is_handler_task<R>::value;
  static constexpr auto& pat = Placed::info.pat;
  static constexpr auto depth_of = capture_depths<Placed>();
  return [&]<std::size_t... J>(std::index_sequence<J...>) -> bind_status {
    using arg_t = std::tuple<std::tuple_element_t<J, args>...>;
    static constexpr param_kind kinds[] = {classify<std::tuple_element_t<J, args>, S...>()...,
                                           param_kind::state};
    static constexpr bool binds_arena = ((kinds[J] == param_kind::arena) || ...);
    using heads = std::conditional_t<binds_response_v<arg_t>, codes<>, Heads>;
    static constexpr bool decodes_query = ((kinds[J] == param_kind::query) || ...);
    static constexpr bool decodes_path =
        ((kinds[J] == param_kind::capture &&
          !std::is_integral_v<std::remove_cvref_t<std::tuple_element_t<J, arg_t>>>) ||
         ...);
    static constexpr std::size_t bodies = ((kinds[J] == param_kind::body ? 1 : 0) + ... + 0);
    static constexpr bool reads_body = takes_body<Placed, bodies>();
    static constexpr bool decodes = decodes_query || decodes_path || reads_body;
    // A coroutine's frame keeps its parameters: a reference to a value bound here would
    // outlive it.
    static_assert(!coroutine ||
                      ((!std::is_reference_v<std::tuple_element_t<J, arg_t>> ||
                        (kinds[J] != param_kind::capture && kinds[J] != param_kind::query &&
                         kinds[J] != param_kind::body)) &&
                       ...),
                  "web: a coroutine handler takes its captures, queries and body by value");
    // Whether this request may decode into the arena: a path capture only with an escape.
    const bool marks = decodes_query || reads_body || (decodes_path && m.escaped);
    const alloc::arena_ref arena = rq.arena();
    // A plain handler's arena handle lives here; a coroutine's in the arena (`kept`), so
    // that it outlives this call.
    std::conditional_t<binds_arena && !coroutine, alloc::arena_handle, no_arena> handle(arena);
    alloc::arena_handle* kept = nullptr;
    // The request the handler binds: `rq`, or a coroutine's over the arena kept for it.
    const http::request* handler_rq = &rq;
    // The converted captures and queries and the body read; the other parameters bind by
    // reference.
    std::tuple<std::conditional_t<kinds[J] == param_kind::capture ||
                                      kinds[J] == param_kind::query || kinds[J] == param_kind::body,
                                  std::remove_cvref_t<std::tuple_element_t<J, arg_t>>, char>...>
        values{};
    const alloc::arena_mark before =
        coroutine || (decodes && marks) ? arena.mark() : alloc::arena_mark{};
    bind_status st = bound;
    (void)((
               [&] {
                 if constexpr (kinds[J] == param_kind::capture) {
                   constexpr std::size_t k = [] {
                     std::size_t n = 0;
                     for (std::size_t i = 0; i < J; ++i)
                       n += kinds[i] == param_kind::capture ? 1 : 0;
                     return n;
                   }();
                   if constexpr (pat.segs[depth_of.at[k]].kind == seg_kind::rest)
                     st = bind_rest(m.rest, m.escaped, arena, std::get<J>(values));
                   else
                     st = bind_capture(m.caps[depth_of.at[k]], m.escaped, arena,
                                       std::get<J>(values));
                 } else if constexpr (kinds[J] == param_kind::query) {
                   st = bind_query(query, arena, std::get<J>(values));
                 } else if constexpr (kinds[J] == param_kind::body) {
                   using U = std::remove_cvref_t<std::tuple_element_t<J, arg_t>>;
                   st = body_parameter<U>::read(rq, rs, std::get<J>(values));
                 }
               }(),
               st == bound) &&
           ...);
    if (st != bound) {
      if constexpr (decodes)
        if (marks)
          (void)arena.rewind(before); // false on an arena that cannot rewind: nothing freed
      return st;
    }
    auto arg = [&]<std::size_t K>() -> decltype(auto) {
      using A = std::tuple_element_t<K, arg_t>;
      using U = std::remove_cvref_t<A>;
      if constexpr (kinds[K] == param_kind::capture || kinds[K] == param_kind::query ||
                    kinds[K] == param_kind::body)
        return static_cast<const U&>(std::get<K>(values));
      else if constexpr (kinds[K] == param_kind::arena && coroutine)
        return static_cast<alloc::arena_handle&>(*kept);
      else if constexpr (kinds[K] == param_kind::arena)
        return (handle); // an arena_handle here: only a handler that binds it reaches this
      else if constexpr (kinds[K] == param_kind::stop)
        return rq.stop();
      else if constexpr (kinds[K] == param_kind::request)
        return static_cast<const http::request&>(*handler_rq);
      else if constexpr (kinds[K] == param_kind::response)
        return static_cast<http::response&>(rs);
      else
        return static_cast<A>(std::get<state_index<U, S...>()>(std::tie(states...)));
    };
    auto call = [&]() -> decltype(auto) {
      using O = typename traits::object;
      if constexpr (std::is_void_v<O>) {
        return Placed::handler(arg.template operator()<J>()...);
      } else {
        auto& object = std::get<state_index<std::remove_const_t<O>, S...>()>(std::tie(states...));
        return (object.*Placed::handler)(arg.template operator()<J>()...);
      }
    };
    if constexpr (coroutine) {
      // Bound: now the kept arena (when the request is bound: the handler may take the
      // arena its frame is in), the arena handle (when bound) and the frame, after the
      // decoded values. A failure gives the arena back to `rq` and rewinds.
      static constexpr bool binds_request = ((kinds[J] == param_kind::request) || ...);
      frame_arena* keep = nullptr;
      alloc::arena_ref live = arena;
      const auto undo = [&]() noexcept {
        if (keep != nullptr)
          keep->frame_ended();
        (void)arena.rewind(before);
        return no_room;
      };
      if constexpr (binds_request) {
        void* at = arena.allocate(sizeof(frame_arena), alignof(frame_arena));
        if (at == nullptr)
          return undo();
        keep = ::new (at) frame_arena(rq); // never destroyed: the arena frees it
        handler_rq = &keep->inner;
        live = handler_rq->arena();
      }
      if constexpr (binds_arena) {
        void* at = live.allocate(sizeof(alloc::arena_handle), alignof(alloc::arena_handle));
        if (at == nullptr)
          return undo();
        kept = ::new (at) alloc::arena_handle(live); // trivially destroyed: the arena frees it
      }
      R task = call();
      if (!task.valid()) // the arena could not hold the frame: the handler never ran
        return undo();
      auto frame = task.release();
      started.hold(frame, frame.promise(), &finish_route<typename R::value_type, heads>, rs, keep);
    } else if constexpr (std::is_void_v<R>) {
      call();
    } else {
      const R r = call();
      write_result<heads>(rs, r);
    }
    return bound;
  }(std::make_index_sequence<std::tuple_size_v<args>>{});
}

} // namespace vtr::web::detail

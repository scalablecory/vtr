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
#include <vtr/arena/arena.hpp>
#include <vtr/charconv/integer.hpp>
#include <vtr/http/server.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/detail/handler.hpp>
#include <vtr/web/detail/heads.hpp>
#include <vtr/web/detail/respond.hpp>
#include <vtr/web/handler_task.hpp>
#include <vtr/web/request_body.hpp>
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
  body,
  body_bytes,
  body_reader,
  cause,
  field
};

// A parameter whose value is made while binding, and kept until the handler is called.
constexpr bool is_kept(param_kind kind) noexcept {
  return kind == param_kind::capture || kind == param_kind::query || kind == param_kind::body ||
         kind == param_kind::body_bytes || kind == param_kind::field;
}

// Whether `Placed` is a filter of a route (behind.hpp), whose value goes on to the handler.
template <class Placed>
concept filter_call_of = requires { Placed::is_filter; };

template <class A, class... State>
consteval param_kind classify() noexcept {
  using U = std::remove_cvref_t<A>;
  constexpr bool mutable_ref =
      std::is_lvalue_reference_v<A> && !std::is_const_v<std::remove_reference_t<A>>;
  if constexpr (is_capture_param<A>)
    return param_kind::capture;
  else if constexpr (web_query<U> && !mutable_ref)
    return param_kind::query;
  else if constexpr (web_field<U> && !mutable_ref)
    return param_kind::field;
  else if constexpr (std::same_as<U, alloc::arena> && mutable_ref)
    return param_kind::arena;
  else if constexpr (std::same_as<A, const http::request&>)
    return param_kind::request;
  else if constexpr (std::same_as<A, http::response&>)
    return param_kind::response;
  else if constexpr (std::same_as<A, io::cancel_token>)
    return param_kind::stop;
  else if constexpr (std::same_as<A, web::cause>)
    return param_kind::cause;
  else if constexpr (body_reader_param<A>)
    return param_kind::body_reader;
  else if constexpr (std::same_as<U, body_bytes> &&
                     (std::same_as<A, U> || std::same_as<A, const U&>))
    return param_kind::body_bytes;
  else if constexpr ((std::derived_from<U, http::request> && !std::same_as<U, http::request>) ||
                     (std::derived_from<U, http::response> && !std::same_as<U, http::response>)) {
    // Decision 0108 item 13: one table serves every version, so a handler takes the
    // version-neutral types; the request's version stays readable as data.
    static_assert(sizeof(A) == 0,
                  "web: a handler names no HTTP version: it takes const http::request& and "
                  "http::response&, not a version's own type (http2::response, ...)");
    return param_kind::state;
  } else if constexpr ((std::same_as<const U, State> || ...)) {
    // What a filter passed, const among the states (behind.hpp), or a state object given as
    // const: by const reference or as a copy (filters.hpp and state_index refuse the others).
    static_assert(((std::same_as<U, std::remove_const_t<State>> ? 1 : 0) + ...) == 1,
                  "web::filter: it passes the type of a state object: pass a type of its own");
    return param_kind::state;
  } else if constexpr ((std::same_as<U, State> || ...) && std::is_lvalue_reference_v<A>) {
    static_assert(((std::same_as<U, State> ? 1 : 0) + ...) == 1,
                  "web::router: two state objects of one type");
    return param_kind::state;
  } else if constexpr (body_parameter<U>::enabled &&
                       (std::same_as<A, U> || std::same_as<A, const U&>)) {
    return param_kind::body;
  } else {
    static_assert(sizeof(A) == 0,
                  "web: a handler parameter binds a state (S&), web::arena&, const "
                  "http::request&, http::response&, io::cancel_token, web::cause, a capture, "
                  "a web::query, a web::field, web::body_bytes or web::body_reader&, a body type "
                  "(<vtr/web/json.hpp>), or what a web::filter of its group passes");
    return param_kind::state;
  }
}

// The index among S... of the state object for a handler that takes an O& (or is a member function
// called on an O), or of what a filter passed (const). A const object is for a const O alone.
template <class O, class... S>
consteval std::size_t state_index() noexcept {
  using U = std::remove_const_t<O>;
  static_assert(((std::same_as<U, std::remove_const_t<S>> ? 1 : 0) + ... + 0) == 1,
                "web::router: a member-function handler needs one state object of its class");
  static_assert(std::is_const_v<O> || !(std::same_as<const O, S> || ...),
                "web::router: this handler can change an object that was given as const; it takes "
                "const S& (a member function is const), or the object is given without const");
  constexpr bool same[] = {std::same_as<U, std::remove_const_t<S>>..., false};
  std::size_t i = 0;
  while (!same[i])
    ++i;
  return i;
}
// The same for a handler's parameter A: a reference, or a copy, which changes nothing.
template <class A, class... S>
inline constexpr std::size_t state_for =
    state_index<std::conditional_t<std::is_reference_v<A>, std::remove_reference_t<A>, const A>,
                S...>();

// A web::cause parameter's value: the router's cause_source state's, or none without one.
template <class... S>
constexpr web::cause cause_of(const S&... states) noexcept {
  if constexpr ((std::same_as<S, web::cause_source> || ...))
    return std::get<state_index<web::cause_source, S...>()>(std::tie(states...)).current;
  else
    return {};
}

// What a failed binding answers: 0 when it bound.
using bind_status = std::uint16_t;
inline constexpr bind_status bound = 0, bad_input = 400, no_room = 500;

// The decoded text of `raw`: borrowed when it has no escape, else in the arena.
inline bind_status decode_text(std::string_view raw, alloc::arena& arena, uri::plus mode,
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
bind_status bind_capture(std::string_view raw, bool escaped, alloc::arena& arena, U& out) noexcept {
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
inline bind_status bind_rest(std::string_view raw, bool escaped, alloc::arena& arena,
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
bind_status bind_query(std::string_view query, alloc::arena& arena, Q& out) noexcept {
  using U = typename Q::value_type;
  std::optional<uri::query_param> found;
  for (const uri::query_param one : uri::query_params(query)) {
    if (!uri::decodes_to(one.name, Q::name, uri::plus::space))
      continue;
    if (found.has_value())
      return bad_input; // which of the two counts nobody can say
    found = one;
  }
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

// Whether a web::result declares an unauthorized_t outcome.
template <class R>
struct challenges : std::false_type {};
template <class T, class... E>
struct challenges<result<T, E...>> : std::bool_constant<(is_unauthorized<E>::value || ...)> {};

// Whether a web::result declares an outcome with a word.
template <class R>
struct words : std::false_type {};
template <class T, class... E>
struct words<result<T, E...>> : std::bool_constant<(has_word<E> || ...)> {};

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
      if (value.location.empty())
        rs.status = 201;
      else
        write_location(rs, value.location);
    }
  } else {
    static_assert(sizeof(R) == 0, "web: a handler returns text, a web::status, a web::result, "
                                  "web::created or a body type (<vtr/web/json.hpp>)");
  }
}

// RFC 9110 15.5.2: a 401 response must carry a WWW-Authenticate field. A runtime status
// (web::status or a result that declares no unauthorized_t) cannot name a challenge, so it
// is answered as 500 Internal Server Error instead of an invalid 401.
constexpr std::uint16_t status_written(std::uint16_t code) noexcept {
  return code == 401 ? 500 : code;
}

// Writes what a handler returned.
template <class R>
void write_outcome(http::response& rs, const R& r) noexcept {
  if constexpr (std::same_as<R, status>) {
    write_status(rs, status_written(r.code));
  } else if constexpr (is_status_of<R>::value) {
    write_status(rs, R::code);
    if constexpr (has_word<R>)
      write_word(rs, R::code, R::mark.substr(1));
  } else if constexpr (is_unauthorized<R>::value) {
    write_unauthorized(rs, R::challenge);
    if constexpr (has_word<R>)
      write_word(rs, R::code, R::mark.substr(1));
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
    if constexpr (challenges<R>::value)
      if (r.code() == 401) {
        write_unauthorized(rs, r.challenge());
        if constexpr (words<R>::value)
          write_word(rs, r.code(), r.word());
        return;
      }
    write_status(rs, status_written(r.code()));
    if constexpr (words<R>::value)
      write_word(rs, r.code(), r.word());
  } else {
    write_value(rs, r);
  }
}

// Whether what a handler returned is a status, and no value whose writing may fail; and the mark
// of the outcome when the response has its status, as it has unless a field found no room.
template <class R>
constexpr bool holds_refusal(const R& r) noexcept {
  if constexpr (is_result<R>::value)
    return !r.has_value();
  else
    return std::same_as<R, status> || is_outcome<R>;
}
template <class R>
constexpr std::string_view mark_of(const R& r, std::uint16_t written) noexcept {
  if constexpr (is_result<R>::value) {
    if (r.code() == written)
      return r.mark();
  } else if constexpr (is_outcome<R>) {
    if (R::code == written)
      return R::mark;
  }
  return refusal_mark<"">::value;
}

// Whether a value whose writing has made `rs` a refusal gave it no body: a body_writer may write
// one of its own there. The 500 of web::created for a location that is none has the library's.
template <class R>
struct may_create : is_created_with<R> {};
template <class T, class... E>
struct may_create<result<T, E...>> : is_created_with<T> {};
template <class R>
bool value_has_no_body(const http::response& rs) noexcept {
  return rs.body_size() == 0 || (may_create<R>::value && rs.status == 500);
}

// Writes what a handler returned, then uses the prepared head of the status written when
// `Heads` (the router's statuses, heads.hpp; none for a handler that binds the response,
// which may set its own fields) holds it and the content type is the default (a body
// type's writer sets its own). In a table whose refusals the program writes (`Heads` is
// refusals_marked), one is marked with its word in place of a body (refuse.hpp).
template <class Heads, class R>
void write_result(http::response& rs, const R& r) noexcept {
  if constexpr (marks_refusals<Heads>) {
    const std::uint16_t before = rs.status;
    write_outcome(rs, r);
    // One over 599 is none, and becomes the server's 500.
    if (rs.status >= 400 && rs.status <= 599 &&
        (holds_refusal(r) || (rs.status != before && value_has_no_body<R>(rs)))) {
      rs.clear_body();
      if (rs.body_size() == 0) // a forwarded one stays
        rs.content_type = mark_of(r, rs.status);
      return;
    }
  } else {
    write_outcome(rs, r);
  }
  if constexpr (!std::same_as<Heads, codes<>> && !std::same_as<Heads, refusals_marked<codes<>>>) {
    if constexpr (may_set_type<R>::value)
      if (rs.content_type != http::default_content_type())
        return;
    use_text_head(rs, head_table<Heads>::views);
  }
}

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

// Whether state `S` is an error page that names the functions of a trace (errors.hpp).
template <class S>
concept names_functions = requires { requires S::names_functions; };

// Calls `Handler` from a function that is this handler's alone, for a table whose error page
// names functions. Where handlers are inlined into the router side by side, a compiler may
// make one of their throws, whose address then is no handler's: the page could not say which
// of them threw. Here the handler, inlined or not, has its throws to itself.
template <auto Handler, class R, class... A>
[[gnu::noinline]] R call_apart(A... args) {
  return Handler(static_cast<A&&>(args)...);
}
template <auto Handler, class R, class Object, class... A>
[[gnu::noinline]] R call_member_apart(Object& object, A... args) {
  return (object.*Handler)(static_cast<A&&>(args)...);
}

// The request a handler binds: its head, arena and stop, with an empty body (bind.hpp).
inline http::request request_without_body(const http::request& rq) noexcept {
  http::request out = rq; // copies the head reference, arena, stream state and stop
  out.body = {};
  return out;
}

// The body_reader a body_reader& parameter binds: only a table with such a route passes
// one (router.hpp).
template <class Reader>
body_reader& reader_of(Reader* reader) noexcept {
  static_assert(std::same_as<Reader, body_reader>, "web: body_reader& without a reader");
  return *reader;
}

template <web_field Field>
bind_status bind_field(const http::request_head& head, Field& out) noexcept {
  return find_field(head, Field::name, out.value, out.present);
}

// What takes a coroutine's result once it is there: a filter's own, or the route's.
template <class Placed, class T, class Heads>
consteval awaited_response::finish_fn finish_of() noexcept {
  if constexpr (filter_call_of<Placed>)
    return Placed::template finish<T, Heads>;
  else
    return &finish_route<T, Heads>;
}

// The compile-time facts and rules of a route's handler parameters: each parameter's kind
// (classify), whether binding decodes into the arena or reads a body parameter, and the
// rules on body parameters and a coroutine handler's frame (which keeps its captures,
// queries and body bytes by value; a body_reader& refers to the router's reader).
template <class Placed, class ArgT, class... S>
struct route_binding {
  using traits = typename Placed::traits;
  using result = typename traits::result;
  using arg_t = ArgT;
  static constexpr bool coroutine = is_handler_task<result>::value;

  template <std::size_t... J>
  static consteval auto make_kinds(std::index_sequence<J...>) noexcept {
    struct out_t {
      param_kind at[sizeof...(J) + 1];
    };
    return out_t{{classify<std::tuple_element_t<J, ArgT>, S...>()..., param_kind::state}};
  }
  static constexpr auto kinds = make_kinds(std::make_index_sequence<std::tuple_size_v<ArgT>>{});

  template <param_kind Kind>
  static consteval bool any_kind() noexcept {
    return []<std::size_t... J>(std::index_sequence<J...>) {
      return ((kinds.at[J] == Kind) || ...);
    }(std::make_index_sequence<std::tuple_size_v<ArgT>>{});
  }
  static constexpr bool decodes_query = any_kind<param_kind::query>();
  static constexpr bool decodes_path = []<std::size_t... J>(std::index_sequence<J...>) {
    return ((kinds.at[J] == param_kind::capture &&
             !std::is_integral_v<std::remove_cvref_t<std::tuple_element_t<J, ArgT>>>) ||
            ...);
  }(std::make_index_sequence<std::tuple_size_v<ArgT>>{});
  static constexpr bool decodes_body = any_kind<param_kind::body>();
  static constexpr std::size_t bodies = []<std::size_t... J>(std::index_sequence<J...>) {
    return ((kinds.at[J] == param_kind::body || kinds.at[J] == param_kind::body_bytes ||
                     kinds.at[J] == param_kind::body_reader
                 ? 1
                 : 0) +
            ... + 0);
  }(std::make_index_sequence<std::tuple_size_v<ArgT>>{});
  static constexpr bool body_rules = takes_body<Placed, bodies>();
  static constexpr bool decodes = decodes_query || decodes_path || decodes_body;
  static_assert(!any_kind<param_kind::body_reader>() || coroutine,
                "web: web::body_reader& is for a coroutine handler (handler_task)");
  template <std::size_t... J>
  static consteval bool refs_by_value(std::index_sequence<J...>) noexcept {
    return ((!std::is_reference_v<std::tuple_element_t<J, ArgT>> ||
             kinds.at[J] == param_kind::body_reader || !is_kept(kinds.at[J])) &&
            ...);
  }
  static consteval bool valid_references() noexcept {
    return refs_by_value(std::make_index_sequence<std::tuple_size_v<ArgT>>{});
  }
  static_assert(!coroutine || valid_references(),
                "web: a coroutine handler takes its captures, queries and body bytes by value");
};

// Binds route `Placed`'s parameters from the matched segments and calls its handler on
// `states`. A plain handler runs here and the response is written from what it returns.
// A coroutine handler's task is built after the binding (its frame in the arena, after
// the decoded values) and given to `started`, not run: the server awaits it. `reader` is
// the body reader a body_reader& parameter binds (nullptr in a table without one). Returns
// the binding's status: 0 when the handler was called or its task built, else 400 or 500
// (the handler not called, the arena rewound to before the binding; 500 too when the
// arena cannot hold the task's frame), or a body_parameter's status (415,
// 413, or 400 with `body_answered` when it wrote its own response). `Heads`: the statuses
// whose prepared heads the router has (heads.hpp's codes).
template <class Placed, class Heads, class Out, class State, class Reader, class... S>
bind_status invoke(Out& started, const State& m, const http::request& rq, http::response& rs,
                   std::string_view query, Reader* reader, S&... states) {
  using traits = typename Placed::traits;
  using args = typename traits::args;
  using R = typename traits::result;
  using binding = route_binding<Placed, args, S...>;
  static constexpr bool coroutine = binding::coroutine;
  static constexpr auto& pat = Placed::info.pat;
  static constexpr auto depth_of = capture_depths<Placed>();
  return [&]<std::size_t... J>(std::index_sequence<J...>) VTR_WEB_FOLD -> bind_status {
    using arg_t = args;
    static constexpr param_kind kinds[] = {classify<std::tuple_element_t<J, args>, S...>()...,
                                           param_kind::state};
    using heads = heads_beside<binds_response_v<arg_t>, Heads>;
    static constexpr bool decodes = binding::decodes;
    (void)binding::body_rules;
    // Whether this request may decode into the arena: a path capture only with an escape.
    const bool marks =
        binding::decodes_query || binding::decodes_body || (binding::decodes_path && m.escaped);
    // What the binders decode into, and what a handler's web::arena& binds.
    alloc::arena& request_arena = rq.arena();
    // The request the handler binds: `rq`, or a coroutine's over the arena kept for it.
    const http::request* handler_rq = &rq;
    // What is made while binding (is_kept); the other parameters bind by reference.
    std::tuple<std::conditional_t<is_kept(kinds[J]),
                                  std::remove_cvref_t<std::tuple_element_t<J, arg_t>>, char>...>
        values{};
    const alloc::arena::position before =
        coroutine || (decodes && marks) ? request_arena.mark() : alloc::arena::position{};
    bind_status st = bound;
    (void)((
               [&] VTR_WEB_FOLD {
                 if constexpr (kinds[J] == param_kind::capture) {
                   constexpr std::size_t k = [] {
                     std::size_t n = 0;
                     for (std::size_t i = 0; i < J; ++i)
                       n += kinds[i] == param_kind::capture ? 1 : 0;
                     return n;
                   }();
                   if constexpr (pat.segs[depth_of.at[k]].kind == seg_kind::rest)
                     st = bind_rest(m.rest, m.escaped, request_arena, std::get<J>(values));
                   else
                     st = bind_capture(m.caps[depth_of.at[k]], m.escaped, request_arena,
                                       std::get<J>(values));
                 } else if constexpr (kinds[J] == param_kind::query) {
                   st = bind_query(query, request_arena, std::get<J>(values));
                 } else if constexpr (kinds[J] == param_kind::body) {
                   using U = std::remove_cvref_t<std::tuple_element_t<J, arg_t>>;
                   st = body_parameter<U>::read(rq, rs, std::get<J>(values));
                 } else if constexpr (kinds[J] == param_kind::body_bytes) {
                   std::get<J>(values) = body_bytes{rq.body};
                 } else if constexpr (kinds[J] == param_kind::field) {
                   st = bind_field(rq.head, std::get<J>(values));
                 }
               }(),
               st == bound) &&
           ...);
    if (st != bound) {
      if constexpr (decodes)
        if (marks)
          request_arena.rewind(before);
      return st;
    }
    auto arg = [&]<std::size_t K>() -> decltype(auto) {
      using A = std::tuple_element_t<K, arg_t>;
      using U = std::remove_cvref_t<A>;
      if constexpr (is_kept(kinds[K]))
        return static_cast<const U&>(std::get<K>(values));
      else if constexpr (kinds[K] == param_kind::body_reader)
        return reader_of(reader);
      else if constexpr (kinds[K] == param_kind::arena)
        return static_cast<alloc::arena&>(request_arena);
      else if constexpr (kinds[K] == param_kind::stop)
        return rq.stop();
      else if constexpr (kinds[K] == param_kind::cause)
        return cause_of(states...);
      else if constexpr (kinds[K] == param_kind::request) {
        if constexpr (coroutine)
          return static_cast<const http::request&>(*handler_rq);
        else
          return request_without_body(rq);
      } else if constexpr (kinds[K] == param_kind::response)
        return static_cast<http::response&>(rs);
      else
        return static_cast<A>(std::get<state_for<A, S...>>(std::tie(states...)));
    };
    auto call = [&]() -> decltype(auto) {
      using O = typename traits::object;
      // A coroutine's body is a function of its own as it is: this only builds its frame.
      static constexpr bool apart = !coroutine && (names_functions<S> || ...);
      if constexpr (std::is_void_v<O>) {
        if constexpr (apart)
          return call_apart<Placed::handler, R, std::tuple_element_t<J, args>...>(
              arg.template operator()<J>()...);
        else
          return Placed::handler(arg.template operator()<J>()...);
      } else {
        auto& object = std::get<state_index<O, S...>()>(std::tie(states...));
        if constexpr (apart)
          return call_member_apart<Placed::handler, R, O, std::tuple_element_t<J, args>...>(
              object, arg.template operator()<J>()...);
        else
          return (object.*Placed::handler)(arg.template operator()<J>()...);
      }
    };
    if constexpr (coroutine) {
      // Bound: now the frame's arena (frame_arena: the request is bound) and the frame, from
      // the frame's arena when there is one (handler_task's frame_arena_among), else from
      // the request's. A failure gives the frame's arena back and rewinds the request's.
      static constexpr bool binds_request = ((kinds[J] == param_kind::request) || ...);
      frame_arena* keep = nullptr;
      const auto undo = [&]() noexcept -> bind_status {
        if (keep != nullptr)
          keep->frame_ended();
        request_arena.rewind(before);
        return no_room;
      };
      const auto finish = [&](R task) -> bind_status {
        if (!task.valid()) // the arena could not hold the frame: the handler never ran
          return undo();
        auto frame = task.release();
        started.hold(frame, frame.promise(), finish_of<Placed, typename R::value_type, heads>(), rs,
                     keep);
        return bound;
      };
      if constexpr (binds_request) {
        http::request shown = request_without_body(rq); // lives until handler_called()
        keep = frame_arena::make(shown); // given back by the awaited_response, or by undo
        if (keep == nullptr)
          return undo();
        handler_rq = &keep->inner();
        R task = call();
        if (!task.valid())
          return undo();
        keep->handler_called(); // the frame's request is now over the request's arena
        return finish(std::move(task));
      } else {
        R task = call();
        return finish(std::move(task));
      }
    } else if constexpr (filter_call_of<Placed>) {
      started.template settle<heads, Placed::handler>(rs, call());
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

// The router: a route table (routes.hpp) and the application's state objects as one
// buffered `http::handler`, the type given to `http::serve`. A table with a coroutine
// route (a handler returning a handler_task, handler_task.hpp) makes it http's awaited
// kind: its call returns an awaited_response, and the chosen coroutine handler runs when
// the server awaits that; a table without one instantiates none of it. A table with a body
// route (a described type, body_bytes or body_reader&, bind.hpp and request_body.hpp) makes it a
// pulling handler (http::pulling_handler): the server calls it after the head, and the
// whole body of a request a whole-body route takes is pulled into the request's arena
// before its parameters bind, while a body_reader route reads the stream as it arrives; a
// route without a body parameter reads no body, and the request a handler binds has an
// empty body. A table without a body route instantiates none of that. A table with an
// events route (events.hpp,
// decision 0117) makes it http's mixed handler (http::mixed_handler): awaited, with
// streams(head) claiming the GET and HEAD requests to an events route's path and stream()
// running that route's handler over an event_writer; a table without one has neither.
//
//   store db;
//   web::router<api, store> app(db);   // api: a web::routes<...> table
//   http::serve(..., app, ...);
//
// Per request it splits the target into path and query (origin-form, or absolute-form
// through uri::split_absolute_target), reads the fields some predicate reads (one pass; none
// when no predicate reads one) and the query parameters some query_is reads (one pass), then
// finds the routes of the path and compares their methods (detail/match.hpp). The route that
// takes the request is recorded, then its parameters bound and its handler called, or
// a coroutine handler's task built (detail/invoke.hpp). When none takes it the answer is, in order:
// the first status a refusing predicate gave (415, 406, or its own), 405 with Allow when the path
// matched with other methods (HEAD with every GET), else 404. A target that is not a request-target
// is 400. Each rejection has a short text body.
//
// A response chosen by the Accept field carries `Vary: Accept` (RFC 9110 12.5.5): every response of
// a route with an accepts predicate (before its handler runs, which may add fields of its own after
// it), and the 406 when no route's type is acceptable. A table without an accepts predicate has
// none of it.
//
// Of the refusals the first: a method no route names and no standard defines (RFC 9110 9.3's eight
// and RFC 5789's PATCH) is 501 (RFC 9110 15.6.2), whatever its target; a route naming one
// (route<"BREW", ...>) routes it. `OPTIONS *` (RFC 9110 9.3.7, RFC 9112 3.2.4) asks about the
// server itself: 200 with an Allow field listing every method the table routes (HEAD with GET) and
// no content (Content-Length: 0); "*" with another method is 400.
//
// A state object that is a Date source (the date_source concept: `unix_time() const`
// giving std::int64_t, or std::optional<std::int64_t> empty while its clock is not set)
// gives the router a unix_time() member of the same type, so http and http2 send Date
// (RFC 9110 6.6.1) on every response while it has a time; without one the router has no
// such member and Date is omitted.
//
// What it relies on: an origin-form target is split on its first '?' and routed without
// uri::parse_target, so its caller has refused a target holding a byte outside visible
// ASCII (0x21 to 0x7E: no control byte, space or non-ASCII). `http`'s request parser and
// `http2`'s pseudo-field checks both do; a server or test that calls the router directly
// does the same. The rest of RFC 9112 3.2.1's grammar is not checked: a '#' or '"' in the
// path is routed as data. Binding's refusals of decoded text (bind.hpp) count on it: in a
// capture or catch-all they look for control bytes only where an escape was decoded.
//
// Errors (decision 0096): the router throws nothing of its own and has no try. Its
// rejections are values (a client chooses how often it sends one). What a handler throws
// passes through to the server's handler boundary, which calls on_failure (below) and
// answers 500 or aborts the stream; whatever the handler set on the response is
// discarded there. A state object that is an error_handler (errors.hpp) writes that 500's
// body instead: the router then has http's failure_response member (decision 0105). A coroutine
// handler's throw comes out of the awaited_response's await, its route recorded first, so
// on_failure names it though other requests ran meanwhile.
//
// A state object that is a refusal_handler (refusals.hpp) writes the body of every refusal,
// the router's, the handlers' and, through http's refusal_response member, the server's.
#pragma once

#include <algorithm>
#include <concepts>
#include <coroutine>
#include <cstdint>
#include <cstring>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/http/server.hpp>
#include <vtr/uri/uri.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/detail/allow.hpp>
#include <vtr/web/detail/behind.hpp>
#include <vtr/web/detail/heads.hpp>
#include <vtr/web/detail/invoke.hpp>
#include <vtr/web/detail/match.hpp>
#include <vtr/web/detail/refuse.hpp>
#include <vtr/web/detail/respond.hpp>
#include <vtr/web/errors.hpp>
#include <vtr/web/handler_task.hpp>
#include <vtr/web/predicates.hpp>
#include <vtr/web/request_body.hpp>
#include <vtr/web/results.hpp>
#include <vtr/web/routes.hpp>

namespace vtr::web {

// What a router refused, by answer, and what its handlers threw. Each counter is
// incremented by the router on that path only: a request a route takes touches none.
struct router_stats {
  std::uint64_t not_found = 0;          // 404: no route, or a predicate that answers 404
  std::uint64_t method_not_allowed = 0; // 405
  std::uint64_t not_acceptable = 0;     // 406
  std::uint64_t unsupported_media = 0;  // 415
  std::uint64_t bad_request = 0;        // 400: a bad target, capture, query, escape or body
  std::uint64_t no_room = 0;  // 500: the arena could not hold a decoded value or a built Allow
  std::uint64_t refused = 0;  // another status: a header predicate's, a body's 413
  std::uint64_t failures = 0; // handlers that threw (on_failure)
  std::uint64_t not_implemented = 0; // 501: a method no route names and no standard defines
  std::uint64_t server_options = 0;  // OPTIONS * answered 200 with Allow
};

// A state object the router reads the time of day from: seconds since 1970 (UTC), as
// std::int64_t, or as std::optional<std::int64_t> that is empty while the clock is not set
// (no Date is sent then). Called on every response, from the server's head formatting,
// which cannot fail: a throw terminates.
template <class T>
concept date_source = requires(const T& clock) {
  { clock.unix_time() } -> std::same_as<std::int64_t>;
} || requires(const T& clock) {
  { clock.unix_time() } -> std::same_as<std::optional<std::int64_t>>;
};

namespace detail {
// The index of the first date_source among `S...` (their count when none is).
template <class... S>
consteval std::size_t first_clock() noexcept {
  std::size_t at = 0;
  (void)((date_source<S> ? false : (++at, true)) && ...);
  return at;
}
// The index of the first error_handler among `S...` (their count when none is).
template <class... S>
consteval std::size_t first_error_handler() noexcept {
  std::size_t at = 0;
  (void)((error_handler<S> ? false : (++at, true)) && ...);
  return at;
}
// The index of the refusal_handler among `S...` (their count when none is).
template <class... S>
consteval std::size_t refusals_at() noexcept {
  static_assert((0 + ... + (refusal_handler<S> ? 1 : 0)) <= 1,
                "web: two state objects have answer_refusal; one writes all refusals");
  static_assert((!refusal_handler_in_vain<S> && ...),
                "web: answer_refusal is called on no request in this form: it is `T "
                "answer_refusal(const web::refused& why) const noexcept`, and returns the body");
  std::size_t at = 0;
  (void)((refusal_handler<S> ? false : (++at, true)) && ...);
  return at;
}
} // namespace detail

// What router::operator() returns for a table with a body route, which the server awaits
// (http's awaited kind): ready when the call answered the request (a table without a
// coroutine route, given a request with no body to pull: none, or a caller that gave it
// whole in `body`); else it holds the task that pulls the body, binds and answers
// (router::pull_body), run when awaited. Not [[nodiscard]]: a caller that gives the whole
// body may drop a ready one. Throws from the await: what the handler threw.
class pulled_response {
public:
  pulled_response() noexcept = default;
  explicit pulled_response(vtr::task<void> pulling) noexcept : task_(std::move(pulling)) {}

  [[nodiscard]] bool await_ready() const noexcept { return !task_.valid(); }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
    return vtr::task<void>::awaiter{task_.handle()}.await_suspend(caller);
  }
  void await_resume() {
    if (task_.valid())
      vtr::task<void>::awaiter{task_.handle()}.await_resume();
  }

private:
  vtr::task<void> task_; // the pulling task, owned; empty when ready
};

// An events route's writer (<vtr/web/events.hpp>, which a table with one includes):
// declared here so the router can stream it without this header including the writer.
class event_writer;
namespace detail {
// `T`, as a type that depends on `D` (so a template names it only when instantiated).
template <class T, class D>
struct dependent {
  using type = T;
};
} // namespace detail

// A route as a log names it: "GET" and "/todos/{id}" (static strings).
struct route_name {
  std::string_view method, path;
};

// A table `Table` over the state objects `State...` (one of each type), each referenced:
// they must outlive the router. A `const S` is one that no handler may change: those of the
// table take it as `const S&`. A member-function handler is called on the state of its
// class. One router may serve any number of connections on its core; a request is
// matched and its handler called within one call, so nothing is shared across requests
// but the state objects and the stats.
template <class Table, class... State>
class router {
  using table = detail::table<Table>;
  using matcher = detail::matcher<table>;
  // Whether a route binds a body parameter (bind.hpp): the router then pulls the body.
  static constexpr bool body_routes = []<std::size_t... I>(std::index_sequence<I...>) {
    return (detail::reads_body<typename table::template at<I>::traits::args>::value || ...);
  }(std::make_index_sequence<table::count>{});
  // Whether route I is an events route (events.hpp), and whether any is: the router is then
  // http's mixed handler (streams, stream).
  template <std::size_t I>
  static constexpr bool event_at =
      detail::is_event_route<std::remove_cvref_t<decltype(table::template at<I>::handler)>>::value;
  static constexpr bool event_routes = []<std::size_t... I>(std::index_sequence<I...>) {
    return (event_at<I> || ...);
  }(std::make_index_sequence<table::count>{});
  // What a dispatch builds a coroutine route's task into (nothing without such a route).
  using pending = std::conditional_t<table::coroutines, awaited_response, detail::no_pending>;
  // What dispatch reports of a body route it did not call (pull_body): that one was chosen,
  // or, in a table with a json_limit, that route's limit (detail::no_body_limit for a route
  // without one; 0 when none was chosen).
  using wanted_body = std::conditional_t<table::body_limits, std::size_t, bool>;
  // Whether any route reads the body as it arrives (`web::body_reader&`), and what
  // pull_body makes to pass through dispatch: a body_reader only then.
  static constexpr bool body_streams = []<std::size_t... I>(std::index_sequence<I...>) {
    return (detail::streams_body<typename table::template at<I>::traits::args>::value || ...);
  }(std::make_index_sequence<table::count>{});
  using reader_type = std::conditional_t<body_streams, body_reader, detail::no_reader>;
  // Whether a state object is the host's cause_source (cause.hpp): the call then gives
  // pull_body, which runs when awaited, after the host's setting has ended, the cause the
  // source held at the call.
  static constexpr bool keeps_cause = (std::same_as<State, cause_source> || ...);

  // The statuses the router answers with a prepared head (detail/heads.hpp): its own
  // refusals (413 and 415 with a body route), its predicates' failure statuses, and those
  // its routes' result types name, but for a route whose handler binds the response.
  template <std::size_t I>
  using route_codes =
      typename detail::codes_of<typename table::template at<I>::traits::result>::type;
  static constexpr auto head_code_set = []<std::size_t... I>(std::index_sequence<I...>) {
    using guards = detail::guard_codes<typename table::guards>;
    constexpr std::size_t named =
        (guards::named + ... + detail::code_array(route_codes<I>{}).size());
    detail::code_set<named + 7 + table::count * detail::max_predicates> s{};
    // The handlers' statuses first: use_text_head walks the list in this order, and a
    // handler's answer (200 most often) is the common one.
    (
        [&] {
          if (!detail::binds_response_v<typename table::template at<I>::traits::args>)
            for (const std::uint16_t c : detail::code_array(route_codes<I>{}))
              s.add(c);
        }(),
        ...);
    guards::add_to(s);
    constexpr std::uint16_t own[] = {400, 404, 405, 500, 501};
    for (const std::uint16_t c : own)
      s.add(c);
    if (body_routes) {
      s.add(413);
      s.add(415);
    }
    for (const detail::route_info& r : table::infos)
      for (std::uint8_t p = 0; p < r.npreds; ++p)
        s.add(r.preds[p].fail);
    return s;
  }(std::make_index_sequence<table::count>{});
  using head_codes = typename detail::codes_from<head_code_set>::type;
  // Whether a state object writes the refusals (refusals.hpp): they are then marked where they
  // are decided, and settle() has it write them once the request has its answer.
  static constexpr bool own_refusals = detail::refusals_at<State...>() < sizeof...(State);
  using heads = std::conditional_t<own_refusals, detail::refusals_marked<head_codes>, head_codes>;

public:
  // The heads the router's responses use (http::head_list): http2's server sends each as
  // its HPACK image (http::heads_of_t).
  using prepared_heads = typename detail::heads_for<head_codes>::type;

  explicit router(State&... states) noexcept : states_(states...) {}

  // With a body route the router is a pulling handler (http::pulling_handler): the server
  // calls it once a request's head is in, and it pulls the body itself, only for a route
  // that binds one.
  static constexpr bool pulls_body = body_routes;

  // Answers one request (http::handler). Without a coroutine or body route it returns
  // nothing, the response written. With a coroutine route (a handler returning a
  // handler_task) it returns an awaited_response, which the server awaits (http's awaited
  // kind): ready when a plain route or a refusal answered; else the chosen handler runs when
  // it is awaited and the response is written when it finishes. With a body route it
  // returns a pulled_response, whose task (frame from the default pool) pulls a whole-body
  // route's body into the request's arena (or hands a body_reader route the stream), then
  // binds and calls as the others do. Throws what a plain handler throws; what a coroutine
  // handler throws comes from the await.
  // A table with filters returns a pulled_response too: ready when the route has none and
  // answered at once, else with the task that runs the route's filters, then the rest (go_on).
  decltype(auto) operator()(const http::request& rq, http::response& rs) {
    if constexpr (table::filtered) {
      vtr::task<void> more;
      detail::first_step first{more};
      dispatch(rq, rs, first);
      settle(rq, rs);
      return pulled_response(std::move(more));
    } else if constexpr (body_routes || (table::coroutines && own_refusals)) {
      if constexpr (!table::coroutines) {
        if (rq.streamed_body() == nullptr) { // nothing to pull: answered now
          detail::no_pending out;
          dispatch(rq, rs, out);
          settle(rq, rs);
          return pulled_response{};
        }
      }
      if constexpr (keeps_cause)
        return pulled_response(pull_body(rq, rs, std::get<cause_source&>(states_).current));
      else
        return pulled_response(pull_body(rq, rs));
    } else if constexpr (table::coroutines || event_routes) {
      // (An events table is awaited, as http's mixed kind needs; ready when not coroutine.)
      awaited_response out;
      dispatch(rq, rs, out);
      settle(rq, rs); // with own_refusals nothing waits here
      return out;
    } else {
      detail::no_pending out;
      dispatch(rq, rs, out);
      settle(rq, rs);
    }
  }

  // Called by the server's handler boundary when a handler threw (decision 0096 item 19):
  // counts it and records which route's handler it was. Never suspends or throws.
  void on_failure(const http::request_head& head, const std::exception* thrown) noexcept {
    (void)head;
    (void)thrown;
    ++stats_.failures;
    last_failure_ = current_;
  }

  // Called by the server's handler boundary after on_failure, for a failure before the head
  // (http's failure_response, decision 0105): the response, emptied to a 500, is the first
  // error_handler state's to write (errors.hpp), and the refusal_handler's when there is none, or
  // it wrote no body for a refusal. Only a router over one of them has this member; without it
  // the server answers a bare 500.
  void failure_response(const http::request_head& head, const std::exception* thrown,
                        http::response& rs) noexcept
    requires((error_handler<State> || ...) || own_refusals)
  {
    if constexpr ((error_handler<State> || ...))
      std::get<detail::first_error_handler<State...>()>(states_).answer_failure(head, thrown, rs);
    if constexpr (own_refusals)
      if (rs.body_size() == 0 && rs.status >= 400 && rs.status <= 599)
        refusal_response(head.method.empty() ? nullptr : &head, {}, rs); // empty: it was taken
  }

  // Called by the server for what it refuses itself (http's refusal_response), with the status
  // and the fields in `rs`, and with its own text: the refusal_handler writes the body. `head` is
  // null for a request that could not be read. Only a router over a refusal_handler has it.
  void refusal_response(const http::request_head* head, std::string_view why,
                        http::response& rs) const noexcept
    requires(own_refusals)
  {
    write_refusal({.status = rs.status, .word = {}, .text = why, .head = head}, rs);
  }

  [[nodiscard]] const router_stats& stats() const noexcept { return stats_; }

  // An events table's choice of kind per request (http::mixed_handler, decision 0117 item
  // 2): true for a GET or HEAD whose target's path (origin-form, or absolute-form's) is an
  // events route's, as written. Only a router whose table has an events route has it.
  bool streams(const http::request_head& head) const noexcept
    requires(event_routes)
  {
    return event_index(head) != table::count;
  }

  // Streams an events route's request (http's streaming kind, for the requests streams()
  // claims): the event stream's head sent as an event is, then the route's handler called with an
  // event_writer over `out` and its state objects; a HEAD gets the head alone. Throws what
  // the handler throws (the server's boundary: on_failure names the route).
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out)
    requires(event_routes)
  {
    (void)body; // a GET's: none
    const std::size_t at = event_index(head);
    current_ = static_cast<std::uint16_t>(at);
    out.content_type = "text/event-stream";
    (void)out.add_field("Cache-Control", "no-cache");
    const bool head_only = head.method == "HEAD";
    const bool sent = co_await out.write(std::string_view(), io::write);
    if (!sent || head_only)
      co_return;
    typename detail::dependent<event_writer, Out>::type writer(out);
    vtr::task<void> run;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
      (void)((at == I ? (run = start_events<I>(writer, head), true) : false) || ...);
    }(std::make_index_sequence<table::count>{});
    co_await std::move(run);
  }

  // The first date_source state's time of day; only a router over one has this member, so
  // the server sends Date only then (and only while an optional one has a time).
  [[nodiscard]] auto unix_time() const noexcept
    requires(date_source<State> || ...)
  {
    return std::get<detail::first_clock<State...>()>(states_).unix_time();
  }

  // The route whose handler threw last (empty before any did).
  [[nodiscard]] route_name last_failure() const noexcept {
    route_name out{};
    [&]<std::size_t... I>(std::index_sequence<I...>) {
      (void)((last_failure_ == I
                  ? (out = {table::template at<I>::method, table::template at<I>::path}, true)
                  : false) ||
             ...);
    }(std::make_index_sequence<table::count>{});
    return out;
  }

private:
  void write_refusal(const refused& why, http::response& rs) const noexcept {
    detail::write_refusal(std::as_const(std::get<detail::refusals_at<State...>()>(states_)), why,
                          rs);
  }
  // Has a refusal that was marked (detail/refuse.hpp) written, on each way out of a request.
  void settle(const http::request& rq, http::response& rs) const noexcept {
    if constexpr (own_refusals) {
      const std::string_view mark = rs.content_type;
      if (!mark.empty() && mark.front() == '\0')
        write_refusal({.status = rs.status,
                       .word = mark.substr(1),
                       .text = {},
                       .head = rq.arena_taken() ? nullptr : &rq.head},
                      rs);
    } else {
      (void)rq;
      (void)rs;
    }
  }
  // The index of the events route a GET or HEAD `head` asks for (streams()), or
  // table::count.
  static std::size_t event_index(const http::request_head& head) noexcept {
    if (head.method != "GET" && head.method != "HEAD")
      return table::count;
    std::string_view path = head.target;
    if (path.empty() || path.front() != '/') {
      const auto t = uri::split_absolute_target(path);
      if (!t.has_value())
        return table::count;
      path = t->path.empty() ? std::string_view("/") : t->path;
    } else {
      path = path.substr(0, path.find('?'));
    }
    std::size_t found = table::count;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
      (void)(((event_at<I> && path == table::template at<I>::path) ? (found = I, true) : false) ||
             ...);
    }(std::make_index_sequence<table::count>{});
    return found;
  }
  // Route I's events handler called with `writer` and what its parameters after the writer
  // name (by type): a state object, or the request's head; an empty task for a route that
  // is not an events route.
  template <std::size_t I, class Writer>
  vtr::task<void> start_events(Writer& writer, const http::request_head& head) {
    if constexpr (event_at<I>) {
      return call_events(table::template at<I>::handler.stream, writer, head);
    } else {
      (void)writer;
      (void)head;
      return {};
    }
  }
  template <class... A>
  using events_fn = vtr::task<void> (*)(event_writer&, A...);
  template <class Writer, class... A>
  vtr::task<void> call_events(events_fn<A...> fn, Writer& writer, const http::request_head& head) {
    (void)head; // for a handler that names no head
    return fn(writer, events_argument<A>(head)...);
  }
  // An events handler's parameter of type `A`: the head for `const http::request_head&`,
  // else the state object of that type.
  template <class A>
  decltype(auto) events_argument(const http::request_head& head) noexcept {
    if constexpr (std::is_same_v<std::remove_cvref_t<A>, http::request_head>)
      return (head);
    else
      return (std::get<detail::state_for<A, State...>>(states_));
  }

  // A body-route table's request: matched once; when the route chosen binds the whole body,
  // the body is pulled into the request's arena (read_whole) and the request matched again
  // with it (the same route: matching reads only the head); a body_reader route and every
  // route without a body parameter are called by that first dispatch, with the reader over
  // the stream for the former. A body that fails is the server's to answer (408, 413, 400;
  // nothing for a peer gone), one the arena cannot hold, or one over the route's
  // json_limit, the router's 413.
  // With the host's cause_source (keeps_cause) the call passes `why`, the cause the source
  // held then (the pack is empty otherwise, so the frame holds none), and each dispatch here
  // binds it.
  template <std::same_as<cause>... Why>
  vtr::task<void> pull_body(const http::request& rq, http::response& rs, Why... why) {
    static_assert(sizeof...(Why) == (keeps_cause ? 1 : 0));
    pending out;
    wanted_body wanted{};
    reader_type reader = make_reader(rq);
    dispatch_caused(rq, rs, out, &wanted, &reader, why...);
    http::request whole = rq; // the same head, arena and stop, with the body pulled
    if (wanted) {
      pulled got; // one await per instantiation: a table without a limit passes none
      if constexpr (table::body_limits)
        got = co_await read_whole(rq, whole.body, wanted);
      else
        got = co_await read_whole(rq, whole.body);
      if (got == pulled::whole)
        dispatch_caused(whole, rs, out, nullptr, &reader, why...);
      else if (got == pulled::too_large)
        refuse(rq, rs, 413);
    }
    if constexpr (table::coroutines)
      co_await out;
    settle(rq, rs);
  }
  // What is left of a request after the first dispatch of a table with filters: those of the
  // route, one after the other, then its body as pull_body has it, then the handler. Each
  // dispatch finds the same route again, as it reads the head alone. `why`: pull_body's.
  template <class... Guards, std::same_as<cause>... Why>
  vtr::task<void> go_on(detail::type_list<Guards...> /*chain*/, const http::request& rq,
                        http::response& rs, Why... why) {
    detail::passed<Guards...> found;
    if constexpr (sizeof...(Guards) != 0) {
      for (std::size_t at = 0; at < sizeof...(Guards); ++at) {
        detail::filter_step<Guards...> step{found, at};
        dispatch_caused(rq, rs, step, nullptr, nullptr, why...);
        co_await step.call;
        if (!step.call.passed) { // answered
          settle(rq, rs);
          co_return;
        }
      }
    }
    pending out; // destroyed before what the filters passed
    detail::last_step<pending, Guards...> last{found, out};
    if constexpr (body_routes) {
      wanted_body wanted{};
      reader_type reader = make_reader(rq);
      dispatch_caused(rq, rs, last, &wanted, &reader, why...);
      http::request whole = rq;
      if (wanted) {
        pulled got;
        if constexpr (table::body_limits)
          got = co_await read_whole(rq, whole.body, wanted);
        else
          got = co_await read_whole(rq, whole.body);
        if (got == pulled::whole)
          dispatch_caused(whole, rs, last, nullptr, &reader, why...);
        else if (got == pulled::too_large)
          refuse(rq, rs, 413);
      }
    } else {
      dispatch_caused(rq, rs, last, nullptr, nullptr, why...);
    }
    if constexpr (table::coroutines)
      co_await out;
    settle(rq, rs);
  }
  // The reader pull_body passes through dispatch: a body_reader over the request's stream
  // for a table with a body_reader& route, else nothing.
  static reader_type make_reader(const http::request& rq) noexcept {
    if constexpr (body_streams)
      return body_reader(rq.streamed_body());
    else {
      (void)rq;
      return {};
    }
  }
  // pull_body's dispatch: with `why`, the cause_source holds it for the call that binds the
  // handler's parameters, and none after it, a throw included.
  template <class Out, std::same_as<cause>... Why>
  void dispatch_caused(const http::request& rq, http::response& rs, Out& out, wanted_body* wanted,
                       reader_type* reader, Why... why) {
    if constexpr (sizeof...(Why) != 0) {
      struct held_cause {
        cause_source& source;
        ~held_cause() { source.current = {}; }
      };
      held_cause held{std::get<cause_source&>(states_)};
      ((held.source.current = why), ...);
      dispatch(rq, rs, out, wanted, reader);
    } else {
      dispatch(rq, rs, out, wanted, reader);
    }
  }

  // How read_whole ended: the body in the arena, too large for it, or failed (the server
  // answers that: 408, 413, 400, or nothing for a peer gone).
  enum class pulled : std::uint8_t { whole, too_large, failed };

  // Pulls the request's whole body into its arena as one span (`out`). A declared length is
  // allocated at once; else the span grows (grow): in place while nothing else allocated after it
  // and its page has the room, by a copy otherwise. With `limit` (a json_limit's bytes; the pack is
  // empty in a table without one, so its frame has no such parameter): too_large for a declared
  // length over it before a byte is read, or as soon as the bytes read pass it.
  template <std::same_as<std::size_t>... Limit>
  static vtr::task<pulled> read_whole(const http::request& rq, std::span<const std::byte>& out,
                                      Limit... limit) {
    static_assert(sizeof...(Limit) <= 1);
    http::body_stream* const stream = rq.streamed_body();
    if (stream == nullptr) { // no body, or a caller that gave it whole (sink::take checks it)
      out = rq.body;
      co_return pulled::whole;
    }
    alloc::arena& memory = rq.arena();
    std::byte* data = nullptr;
    std::size_t size = 0, room = 0;
    if (((rq.head.body == http::framing::length && rq.head.content_length > limit) || ...))
      co_return pulled::too_large;
    if (rq.head.body == http::framing::length && rq.head.content_length != 0) {
      room = static_cast<std::size_t>(rq.head.content_length);
      data = static_cast<std::byte*>(memory.allocate(room, 1));
      if (data == nullptr)
        co_return pulled::too_large;
    }
    for (;;) {
      auto piece = co_await stream->read();
      if (!piece)
        co_return pulled::failed;
      if (piece->empty())
        break;
      if (((piece->size() > limit - size) || ...)) // size <= limit: each piece was checked
        co_return pulled::too_large;
      if (piece->size() > room - size && !grow(memory, data, size, room, piece->size()))
        co_return pulled::too_large;
      std::memcpy(data + size, piece->data(), piece->size());
      size += piece->size();
    }
    out = {data, size};
    co_return pulled::whole;
  }

  // Makes room for `more` bytes after `size` in `data` (of `room`), in place when `data` is
  // the arena's newest allocation and its page has the room (alloc::arena::extend), else in
  // a copy; false when the arena's memory refuses.
  static bool grow(alloc::arena& memory, std::byte*& data, std::size_t size, std::size_t& room,
                   std::size_t more) noexcept {
    const std::size_t extra = std::max(more - (room - size), room); // at least doubles
    if (data != nullptr && memory.extend(data, room, room + extra)) {
      room += extra;
      return true;
    }
    // Something else took the bytes after it, or its page is full: a block of both sizes.
    auto* moved = static_cast<std::byte*>(memory.allocate(room + extra, 1));
    if (moved == nullptr)
      return false;
    if (data != nullptr)
      std::memcpy(moved, data, size);
    data = moved;
    room += extra;
    return true;
  }

  // Matches the request and binds and calls (or, for a coroutine route, builds into `out`)
  // the chosen route's handler, or answers the refusal. With `wanted`, a route that binds
  // a body is not called: *wanted is set instead (pull_body).
  template <class Out>
  void dispatch(const http::request& rq, http::response& rs, Out& out,
                wanted_body* wanted = nullptr, reader_type* reader = nullptr) {
    typename matcher::state s; // it clears what a match reads unset, and only that
    s.head = &rq.head;
    s.method = rq.method();
    std::string_view path, query;
    const std::string_view target = rq.target();
    if (!target.empty() && target.front() == '/') {
      const std::size_t mark = target.find('?');
      path = target.substr(0, mark);
      query = mark == std::string_view::npos ? std::string_view{} : target.substr(mark + 1);
    } else if (target == "*" && rq.method() == "OPTIONS") {
      return answer_options(rq, rs);
    } else if (!split_other(rq, path, query)) {
      return refuse(rq, rs, unknown_method(rq.method()) ? 501 : 400);
    }
    if constexpr (table::fields.size > 0)
      if (rq.head.field_count != 0)
        matcher::read_fields(s, rq.head);
    if constexpr (table::queries.size > 0)
      matcher::read_query(s, query);
    std::conditional_t<detail::router_step<Out>, step_sink<Out>, sink<Out>> k{
        *this, rq, rs, query, out, wanted, reader};
    if (matcher::match(s, k, path))
      return;
    // A route that takes a request names its method, so only a refusal asks about it.
    if (unknown_method(rq.method()))
      s.miss = 501;
    else if (s.miss == 0 && s.allow == 0)
      s.miss = 404;
    if (s.miss != 0)
      return refuse(rq, rs, s.miss);
    return refuse_method(rq, rs, s.allow);
  }

  // Whether no route names `method` and no standard defines it (RFC 9110 15.6.2).
  static bool unknown_method(std::string_view method) noexcept {
    return table::methods.find(method) == table::methods.size && !detail::standard_method(method);
  }

  // The sink the matcher gives the chosen route: it records the route, then binds and
  // calls its handler (a coroutine's task is built into `out`, with the route to record
  // if it throws), or answers the binding's 400 or 500.
  template <class Out>
  struct sink {
    router& self;
    const http::request& rq;
    http::response& rs;
    std::string_view query;
    Out& out;
    wanted_body* wanted; // non-null: a whole-body route's body is to be pulled first (dispatch)
    reader_type* reader; // the request's body_reader when the table has a body_reader& route
    template <std::size_t I>
    void take(const typename matcher::state& s) {
      self.current_ = static_cast<std::uint16_t>(I);
      if constexpr (detail::expects_whole_body<
                        typename table::template at<I>::traits::args>::value) {
        if (wanted != nullptr) {
          if constexpr (table::body_limits)
            *wanted = table::template at<I>::body_limit;
          else
            *wanted = true;
          return;
        }
      }
      if constexpr (table::infos[I].accept >= 0 && !detail::behind_filters<Out>)
        (void)rs.add_field("Vary", "Accept"); // the first field added: there is room
      if constexpr (table::template at<I>::body_limit != detail::no_body_limit) {
        if (rq.body.size() > table::template at<I>::body_limit) // a body given whole
          return self.refuse(rq, rs, 413);
      }
      const detail::bind_status st = std::apply(
          [&](State&... states) {
            if constexpr (detail::router_step<Out>)
              return out.template run<typename table::template at<I>, heads>(s, rq, rs, query,
                                                                             reader, states...);
            else
              return detail::invoke<typename table::template at<I>, heads>(out, s, rq, rs, query,
                                                                           reader, states...);
          },
          self.states_);
      if constexpr (detail::reads_body<typename table::template at<I>::traits::args>::value) {
        if (st & body_answered) { // the body's reader wrote its own response
          self.count(static_cast<std::uint16_t>(st & ~body_answered));
          if constexpr (own_refusals)
            mark_refusal(rs);
          return;
        }
      }
      if (st != detail::bound)
        self.refuse(rq, rs, st);
      else if constexpr (detail::is_handler_task<
                             typename table::template at<I>::traits::result>::value)
        out.record_route(self.current_, static_cast<std::uint16_t>(I));
    }
  };

  // The sink of a table with filters (detail/behind.hpp's steps). The chosen route's handler
  // is called from here only by the last step, or by the first for a route without filters.
  template <class Out>
  struct step_sink {
    router& self;
    const http::request& rq;
    http::response& rs;
    std::string_view query;
    Out& out;
    wanted_body* wanted;
    reader_type* reader;
    template <std::size_t I>
    void take(const typename matcher::state& s) {
      using placed = typename table::template at<I>;
      using chain = typename detail::filters_of<placed>::type;
      static constexpr bool guarded = !std::same_as<chain, detail::type_list<>>;
      if constexpr (std::same_as<Out, detail::first_step>) {
        if constexpr (guarded || detail::expects_whole_body<typename placed::traits::args>::value ||
                      detail::is_handler_task<typename placed::traits::result>::value) {
          if constexpr (guarded && table::infos[I].accept >= 0)
            (void)rs.add_field("Vary", "Accept"); // a filter's answer has it too
          if constexpr (keeps_cause)
            out.more = self.go_on(chain{}, rq, rs, std::get<cause_source&>(self.states_).current);
          else
            out.more = self.go_on(chain{}, rq, rs);
        } else {
          detail::no_pending none;
          sink<detail::no_pending> now{self, rq, rs, query, none, nullptr, nullptr};
          now.template take<I>(s);
        }
      } else if constexpr (!std::same_as<chain, typename Out::chain>) {
        panic("web: a request changed its route behind a filter");
      } else if constexpr (requires { out.call; }) {
        self.current_ = static_cast<std::uint16_t>(I);
        const detail::bind_status st = std::apply(
            [&](State&... states) {
              return out.template run<placed, heads>(s, rq, rs, query, states...);
            },
            self.states_);
        if (st != detail::bound)
          self.refuse(rq, rs, st);
        else
          out.call.record_route(self.current_, static_cast<std::uint16_t>(I));
      } else {
        sink<Out> now{self, rq, rs, query, out, wanted, reader};
        now.template take<I>(s);
      }
    }
  };

  // The path and query of a target not in origin-form: absolute-form (RFC 9112 3.2.2) with
  // an authority is routed by its path ("" is "/"); any other form, a URI without an
  // authority ("example.com:80" parses as scheme and path), or a target that does not
  // parse, false. The host is checked but never used (uri::split_absolute_target, which an
  // image can hold without uri's full parse).
  static bool split_other(const http::request& rq, std::string_view& out_path,
                          std::string_view& out_query) noexcept {
    const auto t = uri::split_absolute_target(rq.target());
    if (!t.has_value())
      return false;
    out_path = t->path.empty() ? std::string_view("/") : t->path;
    out_query = t->query;
    return true;
  }

  void refuse(const http::request& rq, http::response& rs, std::uint16_t code) noexcept {
    (void)rq;
    if constexpr (negotiates)
      if (code == 406) // Accept chose the answer (the header comment)
        (void)rs.add_field("Vary", "Accept");
    count(code);
    write_status(rs, code);
  }

  // The status, its reason as the body, and its prepared head; a refusal's mark in place of
  // these with own_refusals.
  static void write_status(http::response& rs, std::uint16_t code) noexcept {
    if constexpr (own_refusals) {
      if (code >= 400) {
        rs.status = code;
        return mark_refusal(rs);
      }
    }
    detail::write_status(rs, code);
    detail::use_text_head(rs, detail::head_table<head_codes>::views);
  }
  static void mark_refusal(http::response& rs) noexcept {
    rs.clear_body();
    rs.content_type = detail::refusal_mark<"">::value;
  }

  // Whether some route has an accepts predicate: only then can a 406 come from Accept.
  static constexpr bool negotiates = [] {
    for (const detail::route_info& info : table::infos)
      if (info.accept >= 0)
        return true;
    return false;
  }();

  // The table's methods by id, for an Allow field.
  static constexpr auto allow_names = [] {
    struct out_t {
      std::string_view at[table::methods.size];
    } out{};
    for (std::size_t i = 0; i < table::methods.size; ++i)
      out.at[i] = table::methods.at[i];
    return out;
  }();

  // 405 with Allow: a leaf's constant (detail/allow.hpp), or, in a table whose paths may
  // reach several leaves, a union of their sets built in the request's arena (500 when it
  // cannot hold it). The router added no field before: there is room for this one.
  void refuse_method(const http::request& rq, http::response& rs, std::uint32_t allow) noexcept {
    using values = detail::allow_values<table>;
    const std::string_view value = values::find(allow);
    if (!values::unions || !value.empty()) {
      (void)rs.add_field("Allow", value);
    } else if (!detail::write_allow(rs, allow, allow_names.at, rq.arena())) {
      ++stats_.no_room;
      write_status(rs, 500);
      return;
    }
    ++stats_.method_not_allowed;
    write_status(rs, 405);
  }

  // OPTIONS * (RFC 9110 9.3.7): 200, Allow with every method the table routes (a constant),
  // no content.
  void answer_options(const http::request& rq, http::response& rs) noexcept {
    (void)rq;
    (void)rs.add_field("Allow", detail::allow_values<table>::all()); // the first field added
    ++stats_.server_options;
    write_status(rs, 200);
  }
  void count(std::uint16_t code) noexcept {
    switch (code) {
    case 400:
      ++stats_.bad_request;
      break;
    case 404:
      ++stats_.not_found;
      break;
    case 406:
      ++stats_.not_acceptable;
      break;
    case 415:
      ++stats_.unsupported_media;
      break;
    case 500:
      ++stats_.no_room;
      break;
    case 501:
      ++stats_.not_implemented;
      break;
    default:
      ++stats_.refused;
      break;
    }
  }

  std::tuple<State&...> states_;
  router_stats stats_{};
  std::uint16_t current_ = 0xffff;      // the route whose handler is being called
  std::uint16_t last_failure_ = 0xffff; // the route whose handler threw last
};

namespace detail {
// A copy is made of an object that is given as const, and of no other (invoke.hpp, kind_of).
template <class T, class Args>
struct args_take : std::false_type {};
template <class T, class... A>
struct args_take<T, std::tuple<A...>>
    : std::bool_constant<(((std::is_lvalue_reference_v<A> || std::is_const_v<T>) &&
                           std::same_as<std::remove_cvref_t<A>, std::remove_const_t<T>>) ||
                          ...)> {};
template <class T, class Traits>
inline constexpr bool handler_takes =
    args_take<T, typename Traits::args>::value ||
    std::same_as<std::remove_const_t<typename Traits::object>, std::remove_const_t<T>>;
// An events route's own traits are those of the library's wrapper, not of the program's function.
template <class T, class Route>
consteval bool route_takes() noexcept {
  using event = is_event_route<std::remove_cvref_t<decltype(Route::handler)>>;
  if constexpr (event::value)
    return handler_takes<T, typename event::traits>;
  else
    return handler_takes<T, typename Route::traits>;
}
template <class Table, class T, std::size_t... I>
consteval bool any_route_takes(std::index_sequence<I...>) noexcept {
  return (route_takes<T, typename table<Table>::template at<I>>() || ...);
}
template <class T, class Guards>
inline constexpr bool guards_take = false;
template <class T, class... Guards>
inline constexpr bool guards_take<T, type_list<Guards...>> =
    (handler_takes<T, typename Guards::traits> || ...);
} // namespace detail

// Whether some route or filter of `Table` binds a state object of type `T` (a `T&` parameter,
// or a member function of `T`): a composition builds and passes a state object only when its
// table asks for it, so an application that never names it pays nothing for it. A `const T`
// binds as `T` does, also to a parameter that is a copy (`T`); the router then refuses a handler
// or filter that could change it.
template <class Table, class T>
inline constexpr bool binds_state =
    detail::any_route_takes<Table, T>(std::make_index_sequence<detail::table<Table>::count>{}) ||
    detail::guards_take<T, typename detail::table<Table>::guards>;

namespace detail {
template <class Args>
struct args_take_cause : std::false_type {};
template <class... A>
struct args_take_cause<std::tuple<A...>> : std::bool_constant<(std::same_as<A, cause> || ...)> {};
template <class Table, std::size_t... I>
consteval bool any_route_takes_cause(std::index_sequence<I...>) noexcept {
  return (args_take_cause<typename table<Table>::template at<I>::traits::args>::value || ...);
}
template <class Guards>
inline constexpr bool guards_take_cause = false;
template <class... Guards>
inline constexpr bool guards_take_cause<type_list<Guards...>> =
    (args_take_cause<typename Guards::traits::args>::value || ...);
} // namespace detail

// Whether some route or filter of `Table` takes a web::cause (cause.hpp): a host binds a
// cause_source only then.
template <class Table>
inline constexpr bool binds_cause =
    detail::any_route_takes_cause<Table>(std::make_index_sequence<detail::table<Table>::count>{}) ||
    detail::guards_take_cause<typename detail::table<Table>::guards>;

} // namespace vtr::web

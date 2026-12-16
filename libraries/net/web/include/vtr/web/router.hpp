// The router: a route table (routes.hpp) and the application's state objects as one
// buffered `http::handler`, the type given to `http::serve`. A table with a coroutine
// route (a handler returning a handler_task, handler_task.hpp) makes it http's awaited
// kind: its call returns an awaited_response, and the chosen coroutine handler runs when
// the server awaits that; a table without one instantiates none of it.
//
//   store db;
//   web::router<api, store> app(db);   // api: a web::routes<...> table
//   http::serve(..., app, ...);
//
// Per request it reads the method (once, to an id), the path and query of the target
// (origin-form, or absolute-form through uri::split_absolute_target), the fields some
// predicate reads (one pass; none when no predicate reads one) and the query parameters some
// query_is reads (one pass), then walks the table's trie (detail/match.hpp). The route
// that takes the request is recorded, then its parameters bound and its handler called, or
// a coroutine handler's task built (detail/invoke.hpp). When none takes it the answer is, in order:
// the first status a refusing predicate gave (415, 406, or its own), 405 with Allow when the path
// matched with other methods (HEAD with every GET), else 404. A target that is not a request-target
// is 400. Each rejection has a short text body.
//
// Before routing: a method no route names and no standard defines (RFC 9110 9.3's eight and
// RFC 5789's PATCH) is 501 (RFC 9110 15.6.2), whatever its target; a route naming one
// (route<"BREW", ...>) routes it. `OPTIONS *` (RFC 9110 9.3.7, RFC 9112 3.2.4) asks about the
// server itself: 200 with an Allow field listing every method the table routes (HEAD with
// GET) and no content (Content-Length: 0); "*" with another method is 400.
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
#pragma once

#include <concepts>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <utility>
#include <vtr/http/server.hpp>
#include <vtr/uri/uri.hpp>
#include <vtr/web/bind.hpp>
#include <vtr/web/detail/invoke.hpp>
#include <vtr/web/detail/match.hpp>
#include <vtr/web/detail/respond.hpp>
#include <vtr/web/errors.hpp>
#include <vtr/web/handler_task.hpp>
#include <vtr/web/predicates.hpp>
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
  std::uint64_t no_room = 0;  // 500: the arena could not hold a decoded value or the Allow
  std::uint64_t refused = 0;  // another status a header predicate or a body binding gave (413)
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
} // namespace detail

// A route as a log names it: "GET" and "/todos/{id}" (static strings).
struct route_name {
  std::string_view method, path;
};

// A table `Table` over the state objects `State...` (one of each type), each referenced:
// they must outlive the router. A member-function handler is called on the state of its
// class. One router may serve any number of connections on its core; a request is
// matched and its handler called within one call, so nothing is shared across requests
// but the state objects and the stats.
template <class Table, class... State>
class router {
  using table = detail::table<Table>;
  using matcher = detail::matcher<table>;

public:
  explicit router(State&... states) noexcept : states_(states...) {}

  // Answers one request (http::handler). Without a coroutine route it returns nothing, the
  // response written. With one (a handler returning a handler_task) it returns an
  // awaited_response, which the server awaits (http's awaited kind): ready when a plain
  // route or a refusal answered; else the chosen handler runs when it is awaited and the
  // response is written when it finishes. Throws what a plain handler throws; what a
  // coroutine handler throws comes from the await.
  decltype(auto) operator()(const http::request& rq, http::response& rs) {
    if constexpr (table::coroutines) {
      awaited_response out;
      dispatch(rq, rs, out);
      return out;
    } else {
      detail::no_pending out;
      dispatch(rq, rs, out);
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
  // error_handler state's to write (errors.hpp). Only a router over one has this member;
  // without it the server answers a bare 500.
  void failure_response(const http::request_head& head, const std::exception* thrown,
                        http::response& rs) noexcept
    requires(error_handler<State> || ...)
  {
    std::get<detail::first_error_handler<State...>()>(states_).answer_failure(head, thrown, rs);
  }

  [[nodiscard]] const router_stats& stats() const noexcept { return stats_; }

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
  // Matches the request and binds and calls (or, for a coroutine route, builds into `out`)
  // the chosen route's handler, or answers the refusal.
  template <class Out>
  void dispatch(const http::request& rq, http::response& rs, Out& out) {
    typename matcher::state s{};
    s.head = &rq.head;
    s.method = matcher::method_id(rq.method());
    if (s.method == 0xff && !detail::standard_method(rq.method()))
      return refuse(rq, rs, 501);
    std::string_view path, query;
    const std::string_view target = rq.target();
    if (!target.empty() && target.front() == '/') {
      const std::size_t mark = target.find('?');
      path = target.substr(0, mark);
      query = mark == std::string_view::npos ? std::string_view{} : target.substr(mark + 1);
    } else if (target == "*" && rq.method() == "OPTIONS") {
      return answer_options(rq, rs);
    } else if (!split_other(rq, path, query)) {
      return refuse(rq, rs, 400);
    }
    s.escaped = path.find('%') != std::string_view::npos;
    if constexpr (table::fields.size > 0)
      if (rq.head.field_count != 0)
        matcher::read_fields(s, rq.head);
    if constexpr (table::queries.size > 0)
      matcher::read_query(s, query);
    sink<Out> k{*this, rq, rs, query, out};
    if (matcher::match(s, k, path))
      return;
    if (s.miss != 0)
      return refuse(rq, rs, s.miss);
    if (s.allow != 0)
      return refuse_method(rq, rs, s.allow);
    return refuse(rq, rs, 404);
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
    template <std::size_t I>
    void take(const typename matcher::state& s) {
      self.current_ = static_cast<std::uint16_t>(I);
      const detail::bind_status st = std::apply(
          [&](State&... states) {
            return detail::invoke<typename table::template at<I>>(out, s, rq, rs, query, states...);
          },
          self.states_);
      if constexpr (detail::reads_body<typename table::template at<I>::traits::args>::value) {
        if (st & body_answered) { // the body's reader wrote its own response
          self.count(static_cast<std::uint16_t>(st & ~body_answered));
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
    count(code);
    detail::write_status(rs, code);
  }

  // The table's methods by id, for an Allow field.
  static constexpr auto allow_names = [] {
    struct out_t {
      std::string_view at[table::methods.size];
    } out{};
    for (std::size_t i = 0; i < table::methods.size; ++i)
      out.at[i] = table::methods.at[i];
    return out;
  }();

  void refuse_method(const http::request& rq, http::response& rs, std::uint32_t allow) noexcept {
    if (!detail::write_allow(rs, allow, allow_names.at, rq.arena())) {
      ++stats_.no_room;
      detail::write_status(rs, 500);
      return;
    }
    ++stats_.method_not_allowed;
    detail::write_status(rs, 405);
  }

  // OPTIONS * (RFC 9110 9.3.7): 200, Allow with every method the table routes, no content.
  void answer_options(const http::request& rq, http::response& rs) noexcept {
    constexpr std::uint32_t every = table::methods.size >= 32
                                        ? ~std::uint32_t{0}
                                        : (std::uint32_t{1} << table::methods.size) - 1;
    if (!detail::write_allow(rs, every, allow_names.at, rq.arena())) {
      ++stats_.no_room;
      detail::write_status(rs, 500);
      return;
    }
    ++stats_.server_options;
    rs.status = 200;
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
template <class T, class Args>
struct args_take : std::false_type {};
template <class T, class... A>
struct args_take<T, std::tuple<A...>>
    : std::bool_constant<(
          (std::is_lvalue_reference_v<A> && std::same_as<std::remove_cvref_t<A>, T>) || ...)> {};
template <class Table, class T, std::size_t... I>
consteval bool any_route_takes(std::index_sequence<I...>) noexcept {
  using tb = table<Table>;
  return ((args_take<T, typename tb::template at<I>::traits::args>::value ||
           std::same_as<std::remove_const_t<typename tb::template at<I>::traits::object>, T>) ||
          ...);
}
} // namespace detail

// Whether some route of `Table` binds a state object of type `T` (a `T&` parameter, or a
// member function of `T`): a composition builds and passes a state object only when its
// table asks for it, so an application that never names it pays nothing for it.
template <class Table, class T>
inline constexpr bool binds_state =
    detail::any_route_takes<Table, T>(std::make_index_sequence<detail::table<Table>::count>{});

} // namespace vtr::web

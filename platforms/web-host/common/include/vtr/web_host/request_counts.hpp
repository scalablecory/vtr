// Requests by HTTP version and status class for /metrics (decision 0116 amendment A1):
// `request_counter<Events>` is a web_host::request_events (request_log.hpp) that counts each
// answered request by its head's `version_major` (1, 2 from http2, 3 from http3) and its status's
// class (1xx to 5xx), then passes the report on to the event log's `Events` (void: no event log). A
// request whose handler threw counts as 5xx, the 500 the server answers. A host with web::metrics
// serves its handler through logged_handler over a request_counter (with or without
// web::event_log); without the option it builds a no_request_counter, which holds nothing and
// leaves the handler as the event log has it, so none of this is compiled.
//
// What it cannot see: answers the server makes itself (a request the parser refuses, a
// connection refused at the limit), which fill_requests adds from the servers' counters
// (amendment A5: per version where the version is known, else the "unknown" row). Answers
// the router makes before a route (404, 405, 406) do reach this as statuses.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>
#include <vtr/http/server.hpp>
#include <vtr/io/address.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web_host {

class connection_watch; // <vtr/web_host/delivery.hpp>

// The counts: one row per HTTP version (index 0 HTTP/1.x, 1 HTTP/2, 2 HTTP/3), one column
// per status class (index 0 for 1xx to 4 for 5xx).
struct request_counts {
  std::array<std::array<std::uint64_t, 5>, 3> by_version{};

  // Counts one answer of `status` over HTTP `version_major`: 2 is HTTP/2's row, 3 and over
  // HTTP/3's, under 2 HTTP/1.x's; a status under 100 is 1xx's column and one over 599 5xx's
  // (servers write neither).
  void count(std::uint8_t version_major, std::uint16_t status) noexcept {
    const std::size_t row = version_major >= 3 ? 2 : (version_major == 2 ? 1 : 0);
    std::size_t column = status / 100;
    column = column < 1 ? 0 : (column > 5 ? 4 : column - 1);
    ++by_version[row][column];
  }
};

// The request reports of a host with web::metrics (the header comment): counts, then passes
// each report to `*inner` (the event log's events). `inner` must outlive it.
template <class Events>
class request_counter {
public:
  explicit request_counter(Events* inner) noexcept : inner_(inner) {}

  // The event log's operation for the request (decision 0244), which this passes back.
  using op_type = decltype(std::declval<Events&>().request_started(
      std::declval<const http::request_head&>(), std::declval<const io::ipv6_address&>()));
  // `conn`: the connection the event log follows the request on (request_log.hpp), passed
  // on when the events take one.
  [[nodiscard]] op_type request_started(const http::request_head& head,
                                        const io::ipv6_address& peer,
                                        connection_watch* conn = nullptr) noexcept {
    if constexpr (requires { inner_->request_started(head, peer, conn); })
      return inner_->request_started(head, peer, conn);
    else
      return inner_->request_started(head, peer);
  }
  void request(op_type& op, const http::request_head& head, const io::ipv6_address& peer,
               std::uint16_t status, connection_watch* conn = nullptr,
               std::uint32_t stream = 0) noexcept {
    counts_.count(head.version_major, status);
    if constexpr (requires { inner_->request(op, head, peer, status, conn, stream); })
      inner_->request(op, head, peer, status, conn, stream);
    else if constexpr (requires { inner_->request(op, head, peer, status, conn); })
      inner_->request(op, head, peer, status, conn);
    else
      inner_->request(op, head, peer, status);
  }
  // A followed connection's response written whole (logged_handler::response_written):
  // HTTP/1.1's, or HTTP/2 stream `stream`'s.
  void response_written(connection_watch& conn) noexcept
    requires requires(Events& e) { e.response_written(conn); }
  {
    inner_->response_written(conn);
  }
  void response_written(connection_watch& conn, std::uint32_t stream) noexcept
    requires requires(Events& e) { e.response_written(conn, stream); }
  {
    inner_->response_written(conn, stream);
  }
  // HTTP/2 stream `stream`'s response waits for window (logged_handler::window_waiting).
  template <class Wait>
  void window_waiting(connection_watch& conn, std::uint32_t stream, const Wait& wait) noexcept
    requires requires(Events& e) { e.window_waiting(conn, stream, wait); }
  {
    inner_->window_waiting(conn, stream, wait);
  }
  // A live request's step (request_log.hpp's request_step), passed on: counted nowhere.
  template <class Step>
  void request_step(op_type& op, Step step) noexcept
    requires requires(Events& e) { e.request_step(op, step); }
  {
    inner_->request_step(op, step);
  }
  void request_failed(op_type& op, const http::request_head& head, const io::ipv6_address& peer,
                      const connection_watch* conn = nullptr) noexcept {
    counts_.count(head.version_major, 500);
    if constexpr (requires { inner_->request_failed(op, head, peer, conn); })
      inner_->request_failed(op, head, peer, conn);
    else
      inner_->request_failed(op, head, peer);
  }
  [[nodiscard]] const request_counts& counts() const noexcept { return counts_; }

private:
  Events* inner_;
  request_counts counts_; // added to by request and request_failed
};

// With web::metrics and no event log: counts alone; a request's operation is an empty
// token.
template <>
class request_counter<void> {
public:
  explicit request_counter(const void* /*no events*/) noexcept {}

  // No event log: no operation.
  struct op_type {};
  [[nodiscard]] static op_type request_started(const http::request_head& /*head*/,
                                               const io::ipv6_address& /*peer*/) noexcept {
    return {};
  }
  void request(op_type& /*op*/, const http::request_head& head, const io::ipv6_address& /*peer*/,
               std::uint16_t status) noexcept {
    counts_.count(head.version_major, status);
  }
  void request_failed(op_type& /*op*/, const http::request_head& head,
                      const io::ipv6_address& /*peer*/) noexcept {
    counts_.count(head.version_major, 500);
  }
  [[nodiscard]] const request_counts& counts() const noexcept { return counts_; }

private:
  request_counts counts_; // added to by request and request_failed
};

// Without web::metrics: nothing; the handler is served over the event log's events as is.
struct no_request_counter {
  explicit no_request_counter(const void* /*events*/) noexcept {}
};

// The counter of a host with (`Counted`) or without web::metrics over the event log's
// `Events` (void: no event log).
template <bool Counted, class Events>
using request_counter_for =
    std::conditional_t<Counted, request_counter<Events>, no_request_counter>;
// What a host's served_handler reports to: the counter, or the event log's events.
template <bool Counted, class Events>
using served_events_for = std::conditional_t<Counted, request_counter<Events>, Events>;

// The pointer a host's served_handler takes: the counter with web::metrics, else `events`.
template <class Events>
request_counter<Events>* served_events(request_counter<Events>& counter,
                                       const void* /*events*/) noexcept {
  return &counter;
}
template <class Pointer>
Pointer served_events(no_request_counter& /*counter*/, Pointer events) noexcept {
  return events;
}

// `requests` of /metrics (Metrics: web::server_metrics) from `counts`, with the server's
// own refusals (amendment A5): HTTP/1.1's are `server`'s parse refusals (every connection
// without an HTTP/2 preface reaches the HTTP/1 parser), HTTP/2's `h2`'s 431s and stream
// errors (H2: http2::server_stats, with web::h2; none without), and the connections
// `server` refused at the limit before reading a byte, whose version is unknown. HTTP/3's
// row has its counts; its refusals are fill_h3's (metrics_fill.hpp, amendment A6).
template <class Metrics, class H2 = void>
void fill_requests(Metrics& out, const request_counts& counts, const http::server_stats& server,
                   const H2* h2 = nullptr) noexcept {
  const auto row = [&](std::size_t version) {
    const auto& counted = counts.by_version[version];
    return decltype(out.requests->http1){.c1xx = counted[0],
                                         .c2xx = counted[1],
                                         .c3xx = counted[2],
                                         .c4xx = counted[3],
                                         .c5xx = counted[4]};
  };
  out.requests.emplace();
  out.requests->http1 = row(0);
  out.requests->http1.bad_requests = server.bad_requests;
  out.requests->http2 = row(1);
  if constexpr (!std::is_void_v<H2>)
    if (h2 != nullptr)
      out.requests->http2.bad_requests = h2->too_large + h2->protocol.stream_errors;
  out.requests->http3 = row(2);
  out.requests->unknown.refused = server.rejected_connections;
}

} // namespace vtr::web_host

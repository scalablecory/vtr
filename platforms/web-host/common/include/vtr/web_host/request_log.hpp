// The host's wrapper around an application's handler that reports each request (decision
// 0108 item 24): `logged_handler<Handler, Events>` is an http handler of the same kind as
// `Handler` (buffered, awaited, or mixed: web::router's; a mixed handler's streamed
// requests are reported when their stream ends), which tells `Events` what was asked and
// by whom before it calls it, and what was answered after (decision 0244: a request is an
// operation, its start before the handler and its end after):
//
//   op = events.request_started(head, peer)    before the handler; `op` is what Events
//                                              returns (a log operation's token, or an
//                                              empty type), kept until the end
//   events.request(op, head, peer, status)     the response's status, at the end of the
//                                              handler (the response not yet sent)
//   events.request_failed(op, head, peer)      the handler threw (the server answers 500)
//   events.request_step(op, step)              optional: what the request does now, once
//                                              per step (request_step): reading its body
//                                              (a pulling handler's request with one, as
//                                              its handler is called) or streaming its
//                                              response (a streamed request, at its start)
//
// `peer` is the connection's remote end, which the servers give a handler that asks for it
// (vtr/http/peer.hpp; an IPv4 peer mapped); over a stream that does not know it, the
// unspecified address.
//
// The report is made where the handler's call (a plain route) or its await (a coroutine route)
// ends, by a guard that sees whether it ended by a throw; the wrapper catches nothing, so the
// server's handler boundary (decision 0096 item 19) is unchanged. The handler's other members the
// server reads (on_failure, failure_response, refusal_response, unix_time) are passed through. A
// host builds one only for an application that passes web::event_log; without it the host serves
// the handler itself, so none of this is compiled.
#pragma once

#include <coroutine>
#include <cstdint>
#include <exception>
#include <type_traits>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/address.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/cause.hpp>

namespace vtr::web_host {

class connection_watch; // <vtr/web_host/delivery.hpp>
struct wait_resumed;    // <vtr/web_host/delivery.hpp>

// What a request report is given; every member is called on the server's core.
template <class E>
concept request_events =
    requires(E& e, const http::request_head& head, const io::ipv6_address& peer) {
      { e.request_started(head, peer) } noexcept;
      requires requires(decltype(e.request_started(head, peer))& op) {
        { e.request(op, head, peer, std::uint16_t{200}) } noexcept;
        { e.request_failed(op, head, peer) } noexcept;
      };
    };

// A step of a request the events may be told (request_step, the header comment).
enum class request_step : std::uint8_t {
  reading_body, // a pulling handler is called for a request with a body: it reads it first
  streaming,    // a streamed request's handler is called: it writes its response as it goes
};

// The token request_started returns.
template <class E>
using request_op_t = decltype(std::declval<E&>().request_started(
    std::declval<const http::request_head&>(), std::declval<const io::ipv6_address&>()));

namespace detail {

// What a report names besides the outcome: the request's head, its peer, the connection
// the events follow it on (null: none, or events that follow no connection), and its
// HTTP/2 stream (0: none; logged_handler::stream_started).
struct request_seen {
  const http::request_head* head;
  io::ipv6_address peer;
  connection_watch* conn = nullptr;
  std::uint32_t stream = 0;
};

// `events.request_started` for `seen`: with its connection when the events take one.
template <class Events>
[[nodiscard]] auto started(Events& events, const request_seen& seen) noexcept {
  if constexpr (requires { events.request_started(*seen.head, seen.peer, seen.conn); })
    return events.request_started(*seen.head, seen.peer, seen.conn);
  else
    return events.request_started(*seen.head, seen.peer);
}
// `events.request` for `seen`'s answer of `status`, likewise.
template <class Events, class Op>
void answered(Events& events, Op& op, const request_seen& seen, std::uint16_t status) noexcept {
  if constexpr (requires {
                  events.request(op, *seen.head, seen.peer, status, seen.conn, seen.stream);
                })
    events.request(op, *seen.head, seen.peer, status, seen.conn, seen.stream);
  else if constexpr (requires { events.request(op, *seen.head, seen.peer, status, seen.conn); })
    events.request(op, *seen.head, seen.peer, status, seen.conn);
  else
    events.request(op, *seen.head, seen.peer, status);
}
// `events.request_failed` for `seen`, likewise.
template <class Events, class Op>
void threw(Events& events, Op& op, const request_seen& seen) noexcept {
  if constexpr (requires { events.request_failed(op, *seen.head, seen.peer, seen.conn); })
    events.request_failed(op, *seen.head, seen.peer, seen.conn);
  else
    events.request_failed(op, *seen.head, seen.peer);
}

// Reports one request when it is destroyed: the response's status when finish() was
// called, a failure otherwise (the handler's call or await ended by a throw). `Response`
// is http::response, or a streamed request's response_stream (its status field). Holds the
// request's operation token (`op`, from request_started) until then: in a coroutine's frame
// the report is, so an empty token takes no byte of it.
template <class Events, class Response = http::response>
class request_report {
public:
  using op_type = request_op_t<Events>;

  request_report(Events& events, const request_seen& seen, const Response& rs, op_type op) noexcept
      : events_(&events), seen_(&seen), rs_(&rs), op_(std::move(op)) {}
  request_report(const request_report&) = delete;
  request_report& operator=(const request_report&) = delete;
  ~request_report() {
    if (handed_off_)
      return;
    if (finished_)
      answered(*events_, op_, *seen_, rs_->status);
    else
      threw(*events_, op_, *seen_);
  }
  void finish() noexcept { finished_ = true; }
  // Tells the events `step`, when they take steps (nothing is compiled otherwise).
  void step(request_step step) noexcept {
    if constexpr (requires { events_->request_step(op_, step); })
      events_->request_step(op_, step);
  }
  // The request's operation, as a handler's web::cause names it (id 0: none).
  [[nodiscard]] web::cause cause() const noexcept {
    if constexpr (requires { op_.id().value; })
      return {op_.id().value};
    else
      return {};
  }
  // Another report makes this one's (an awaited answer's, when its await ends): the token
  // goes to it.
  [[nodiscard]] op_type hand_off() noexcept {
    handed_off_ = true;
    return std::move(op_);
  }

private:
  Events* events_;
  const request_seen* seen_;
  const Response* rs_;
  [[no_unique_address]] op_type op_; // the request's operation; ended by the destructor
  bool finished_ = false;            // the handler returned; set by finish
  bool handed_off_ = false;          // set by hand_off: this one reports nothing
};

// Sets `*causes` (when given) to a request's cause for one call of the router, and resets
// it at the end of the scope.
class caused_call {
public:
  caused_call(web::cause_source* causes, web::cause cause) noexcept : causes_(causes) {
    if (causes_ != nullptr)
      causes_->current = cause;
  }
  caused_call(const caused_call&) = delete;
  caused_call& operator=(const caused_call&) = delete;
  ~caused_call() {
    if (causes_ != nullptr)
      causes_->current = {};
  }

private:
  web::cause_source* causes_;
};

// An awaited handler's answer with the report made when its await ends.
template <class Answer, class Events>
class reported_answer {
public:
  using op_type = request_op_t<Events>;

  reported_answer(Answer&& answer, Events& events, const request_seen& seen,
                  const http::response& rs, op_type op) noexcept
      : answer_(std::move(answer)), events_(&events), seen_(seen), rs_(&rs), op_(std::move(op)) {}

  [[nodiscard]] bool await_ready() noexcept { return answer_.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> caller) noexcept {
    return answer_.await_suspend(caller);
  }
  // Throws: what the handler let escape (reported as a failure first).
  void await_resume() {
    request_report<Events> report(*events_, seen_, *rs_, std::move(op_));
    answer_.await_resume();
    report.finish();
  }

private:
  Answer answer_;
  Events* events_;
  request_seen seen_;
  const http::response* rs_;
  [[no_unique_address]] op_type op_; // the request's operation, for await_resume's report
};

} // namespace detail

// `Handler` with each request reported to `Events` (the header comment). Both must outlive
// it.
template <http::handler Handler, request_events Events>
class logged_handler {
public:
  // `causes`, when given (an application whose routes take web::cause:
  // application_state::causes), is set to each request's operation for the call of
  // `handler` that binds its handler's parameters, and reset after it; it must outlive this.
  logged_handler(Handler& handler, Events& events, web::cause_source* causes = nullptr) noexcept
      : handler_(&handler), events_(&events), causes_(causes) {}

  // A pulling handler stays one (http::pulling_handler): its server calls it after the head.
  static constexpr bool pulls_body = http::pulling_handler<Handler>;
  // The handler's prepared heads (http::head_list), so http2 sends their HPACK images.
  using prepared_heads = http::heads_of_t<Handler>;

  // Answers as `Handler` does, and reports the request from `peer` (http::peer_handler:
  // the servers call this form when their stream knows the peer).
  // Throws: what the handler throws (reported as a failure first).
  decltype(auto) operator()(const http::request& rq, http::response& rs,
                            const io::ipv6_address& peer) {
    const detail::request_seen seen{&rq.head, peer, conn_, stream_};
    using answer = decltype((*handler_)(rq, rs));
    // A plain route's throw comes from the call, a coroutine route's from the await.
    detail::request_report<Events> report(*events_, seen, rs, detail::started(*events_, seen));
    if constexpr (pulls_body)
      if (rq.head.body != http::framing::none)
        report.step(request_step::reading_body);
    // The cause for this call alone (a handler's parameter copies it), reset after it,
    // a throw included.
    const detail::caused_call call(causes_, report.cause());
    if constexpr (std::is_void_v<answer>) {
      (*handler_)(rq, rs);
      report.finish();
    } else {
      // The call first: when it throws, `report` still holds the token and reports it.
      answer made = (*handler_)(rq, rs);
      detail::reported_answer<answer, Events> reported(std::move(made), *events_, seen, rs,
                                                       report.hand_off());
      return reported;
    }
  }
  // As above, from a peer the stream does not know: the unspecified address.
  decltype(auto) operator()(const http::request& rq, http::response& rs) {
    return (*this)(rq, rs, io::ipv6_address{});
  }

  // A mixed handler stays one (http::mixed_handler): the requests `Handler` streams are
  // streamed through stream() below. Only a wrapper over a mixed handler has these.
  bool streams(const http::request_head& head) const noexcept
    requires(http::mixed_handler<Handler>)
  {
    return handler_->streams(head);
  }
  // Streams as `Handler` does, and reports the request from `peer` when its stream ends:
  // the status the stream sent (a failure when it ended by a throw), `took` the stream's
  // whole life (http::peer_streaming_handler: the servers call this form when their
  // connection knows the peer).
  // Throws: what the handler throws (reported as a failure first).
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out,
                         io::ipv6_address peer)
    requires(http::mixed_handler<Handler>)
  {
    const detail::request_seen seen{&head, peer, conn_, stream_};
    detail::request_report<Events, Out> report(*events_, seen, out,
                                               detail::started(*events_, seen));
    report.step(request_step::streaming);
    co_await handler_->stream(head, body, out);
    report.finish();
  }
  // As above, from a peer the connection does not know: the unspecified address.
  template <class Body, class Out>
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out)
    requires(http::mixed_handler<Handler>)
  {
    return stream(head, body, out, io::ipv6_address{});
  }

  void on_failure(const http::request_head& head, const std::exception* thrown) noexcept
    requires requires(Handler& h) { h.on_failure(head, thrown); }
  {
    handler_->on_failure(head, thrown);
  }
  void failure_response(const http::request_head& head, const std::exception* thrown,
                        http::response& rs) noexcept
    requires requires(Handler& h) { h.failure_response(head, thrown, rs); }
  {
    handler_->failure_response(head, thrown, rs);
  }
  void refusal_response(const http::request_head* head, std::string_view why,
                        http::response& rs) noexcept
    requires(http::refusing_handler<Handler>)
  {
    handler_->refusal_response(head, why, rs);
  }
  // The handler's Date source as it gives it: seconds, or an optional of them (an NTP clock
  // not yet set: no Date).
  [[nodiscard]] auto unix_time() const noexcept
    requires requires(const Handler& h) { h.unix_time(); }
  {
    return handler_->unix_time();
  }

  [[nodiscard]] Handler& inner() noexcept { return *handler_; }

  // A copy for one connection the events follow (delivery.hpp: its requests are its
  // children, their ends held for delivery), which must outlive the copy.
  [[nodiscard]] logged_handler with_connection(connection_watch& conn) const noexcept {
    logged_handler copy = *this;
    copy.conn_ = &conn;
    return copy;
  }
  // The HTTP/1.1 server wrote a response whole (http::connection's hook): on a followed
  // connection, the held end waits for those bytes to be sent (delivery.hpp).
  void response_written() noexcept {
    if constexpr (requires(Events& e, connection_watch& c) { e.response_written(c); })
      if (conn_ != nullptr)
        events_->response_written(*conn_);
  }
  // The HTTP/2 server's hooks (http2's server.hpp, "Told"), with events that follow
  // connections: the stream each call serves, which its report names, and each stream's
  // response written whole, after which its held end waits for those bytes to be sent.
  void stream_started(std::uint32_t stream) noexcept
    requires requires(Events& e, connection_watch& c) { e.response_written(c, stream); }
  {
    stream_ = stream;
  }
  void response_written(std::uint32_t stream) noexcept
    requires requires(Events& e, connection_watch& c) { e.response_written(c, stream); }
  {
    if (conn_ != nullptr)
      events_->response_written(*conn_, stream);
  }
  // Its stream's response waits for flow-control window (http2::window_wait, from the server's
  // window_waiting), passed to the events (event_log.hpp's, which write it on the request's
  // operation).
  template <class Wait>
  void window_waiting(std::uint32_t stream, const Wait& wait) noexcept
    requires requires(Events& e, connection_watch& c) { e.window_waiting(c, stream, wait); }
  {
    if (conn_ != nullptr)
      events_->window_waiting(*conn_, stream, wait);
  }
  // That wait's end (the server's window_waited), passed on as a wait_resumed. A template
  // so that the type, declared here alone, is complete where it is called (the events
  // include delivery.hpp).
  template <class End = wait_resumed>
  void window_waited(std::uint32_t stream) noexcept
    requires requires(Events& e, connection_watch& c) { e.window_waiting(c, stream, End{}); }
  {
    if (conn_ != nullptr)
      events_->window_waiting(*conn_, stream, End{});
  }
  // For an HTTP/3 server's calls (h3_handshakes.hpp's h3_told): the connection the next call
  // serves (null: one the events do not follow) and its stream's held-end key.
  void told_stream(connection_watch* conn, std::uint32_t stream) noexcept {
    conn_ = conn;
    stream_ = stream;
  }

private:
  Handler* handler_;
  Events* events_;
  web::cause_source* causes_; // set for each call when given; null: no route takes a cause
  // Set in a with_connection copy, or before each HTTP/3 call (told_stream); null: none.
  connection_watch* conn_ = nullptr;
  // The next call's stream: HTTP/2's (stream_started) or HTTP/3's key (told_stream).
  std::uint32_t stream_ = 0;
};

// The handler a host serves: `Handler` wrapped in a logged_handler over `Events`, or, when
// `Events` is void (no event log), `Handler` itself, with nothing of this file compiled.
// Both must outlive it, and so must `causes` (application_state::causes: null when no route
// takes a web::cause), which only a logged handler sets.
template <class Handler, class Events>
class served_handler {
public:
  served_handler(Handler& handler, Events* events, web::cause_source* causes = nullptr) noexcept
      : logged_(handler, *events, causes) {}
  [[nodiscard]] logged_handler<Handler, Events>& get() noexcept { return logged_; }

private:
  logged_handler<Handler, Events> logged_;
};
// No event log: the handler itself.
template <class Handler>
class served_handler<Handler, void> {
public:
  served_handler(Handler& handler, const void* /*no events*/,
                 const web::cause_source* /*causes*/ = nullptr) noexcept
      : handler_(&handler) {}
  [[nodiscard]] Handler& get() noexcept { return *handler_; }

private:
  Handler* handler_;
};

} // namespace vtr::web_host

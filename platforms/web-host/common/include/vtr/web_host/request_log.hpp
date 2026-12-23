// The host's wrapper around an application's handler that reports each request (decision
// 0108 item 24): `logged_handler<Handler, Events>` is an http handler of the same kind as
// `Handler` (buffered, awaited, or mixed: web::router's; a mixed handler's streamed
// requests are reported when their stream ends), which calls it and then tells `Events`
// what was asked, by whom, and what was answered:
//
//   events.request(head, peer, status, took)   the response's status; `took` from the call
//                                              to the end of the handler (the response
//                                              not yet sent)
//   events.request_failed(head, peer, took)    the handler threw (the server answers 500)
//
// `peer` is the connection's remote end, which the servers give a handler that asks for it
// (vtr/http/peer.hpp; an IPv4 peer mapped); over a stream that does not know it, the
// unspecified address.
//
// The report is made where the handler's call (a plain route) or its await (a coroutine
// route) ends, by a guard that sees whether it ended by a throw; the wrapper catches
// nothing, so the server's handler boundary (decision 0096 item 19) is unchanged. The
// handler's other members the server reads (on_failure, failure_response, unix_time) are
// passed through. A host builds one only for an application that passes web::event_log;
// without it the host serves the handler itself, so none of this is compiled.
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

namespace vtr::web_host {

// What a request report is given; every member is called on the server's core.
template <class E>
concept request_events = requires(E& e, const http::request_head& head,
                                  const io::ipv6_address& peer, time::duration took) {
  { e.request(head, peer, std::uint16_t{200}, took) } noexcept;
  { e.request_failed(head, peer, took) } noexcept;
  { e.now() } noexcept -> std::same_as<time::instant>;
};

namespace detail {

// What a report names besides the outcome: the request's head, its peer and its start.
struct request_seen {
  const http::request_head* head;
  io::ipv6_address peer;
  time::instant start;
};

// Reports one request when it is destroyed: the response's status when finish() was
// called, a failure otherwise (the handler's call or await ended by a throw). `Response`
// is http::response, or a streamed request's response_stream (its status field).
template <class Events, class Response = http::response>
class request_report {
public:
  request_report(Events& events, const request_seen& seen, const Response& rs) noexcept
      : events_(&events), seen_(&seen), rs_(&rs) {}
  request_report(const request_report&) = delete;
  request_report& operator=(const request_report&) = delete;
  ~request_report() {
    if (handed_off_)
      return;
    const time::duration took = events_->now() - seen_->start;
    if (finished_)
      events_->request(*seen_->head, seen_->peer, rs_->status, took);
    else
      events_->request_failed(*seen_->head, seen_->peer, took);
  }
  void finish() noexcept { finished_ = true; }
  // Another report makes this one's (an awaited answer's, when its await ends).
  void hand_off() noexcept { handed_off_ = true; }

private:
  Events* events_;
  const request_seen* seen_;
  const Response* rs_;
  bool finished_ = false;   // the handler returned; set by finish
  bool handed_off_ = false; // set by hand_off: this one reports nothing
};

// An awaited handler's answer with the report made when its await ends.
template <class Answer, class Events>
class reported_answer {
public:
  reported_answer(Answer&& answer, Events& events, const request_seen& seen,
                  const http::response& rs) noexcept
      : answer_(std::move(answer)), events_(&events), seen_(seen), rs_(&rs) {}

  [[nodiscard]] bool await_ready() noexcept { return answer_.await_ready(); }
  decltype(auto) await_suspend(std::coroutine_handle<> caller) noexcept {
    return answer_.await_suspend(caller);
  }
  // Throws: what the handler let escape (reported as a failure first).
  void await_resume() {
    request_report<Events> report(*events_, seen_, *rs_);
    answer_.await_resume();
    report.finish();
  }

private:
  Answer answer_;
  Events* events_;
  request_seen seen_;
  const http::response* rs_;
};

} // namespace detail

// `Handler` with each request reported to `Events` (the header comment). Both must outlive
// it.
template <http::handler Handler, request_events Events>
class logged_handler {
public:
  logged_handler(Handler& handler, Events& events) noexcept
      : handler_(&handler), events_(&events) {}

  // A pulling handler stays one (http::pulling_handler): its server calls it after the head.
  static constexpr bool pulls_body = http::pulling_handler<Handler>;
  // The handler's prepared heads (http::head_list), so http2 sends their HPACK images.
  using prepared_heads = http::heads_of_t<Handler>;

  // Answers as `Handler` does, and reports the request from `peer` (http::peer_handler:
  // the servers call this form when their stream knows the peer).
  // Throws: what the handler throws (reported as a failure first).
  decltype(auto) operator()(const http::request& rq, http::response& rs,
                            const io::ipv6_address& peer) {
    const detail::request_seen seen{&rq.head, peer, events_->now()};
    using answer = decltype((*handler_)(rq, rs));
    // A plain route's throw comes from the call, a coroutine route's from the await.
    detail::request_report<Events> report(*events_, seen, rs);
    if constexpr (std::is_void_v<answer>) {
      (*handler_)(rq, rs);
      report.finish();
    } else {
      detail::reported_answer<answer, Events> reported((*handler_)(rq, rs), *events_, seen, rs);
      report.hand_off();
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
    const detail::request_seen seen{&head, peer, events_->now()};
    detail::request_report<Events, Out> report(*events_, seen, out);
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
  // The handler's Date source as it gives it: seconds, or an optional of them (an NTP clock
  // not yet set: no Date).
  [[nodiscard]] auto unix_time() const noexcept
    requires requires(const Handler& h) { h.unix_time(); }
  {
    return handler_->unix_time();
  }

  [[nodiscard]] Handler& inner() noexcept { return *handler_; }

private:
  Handler* handler_;
  Events* events_;
};

// The handler a host serves: `Handler` wrapped in a logged_handler over `Events`, or, when
// `Events` is void (no event log), `Handler` itself, with nothing of this file compiled.
// Both must outlive it.
template <class Handler, class Events>
class served_handler {
public:
  served_handler(Handler& handler, Events* events) noexcept : logged_(handler, *events) {}
  [[nodiscard]] logged_handler<Handler, Events>& get() noexcept { return logged_; }

private:
  logged_handler<Handler, Events> logged_;
};
// No event log: the handler itself.
template <class Handler>
class served_handler<Handler, void> {
public:
  served_handler(Handler& handler, const void* /*no events*/) noexcept : handler_(&handler) {}
  [[nodiscard]] Handler& get() noexcept { return *handler_; }

private:
  Handler* handler_;
};

} // namespace vtr::web_host

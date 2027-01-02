// server.hpp's objects for each request (`for_one`): made, reached and given back; the serve with
// a time for the last answers; and the refusals in a handler's words. Part of server.hpp, which
// includes it at its end; included first, it includes server.hpp. A server whose handler serves all
// requests itself takes object_of and handler_of from here, which cost it nothing.
#pragma once

#include <vtr/http3/server.hpp> // IWYU pragma: keep

namespace vtr::http3 {

namespace detail {
// The server's own text for a refusing_handler, the words of HTTP/1.1's server.
constexpr std::string_view why_refused(std::uint16_t status) noexcept {
  switch (status) {
  case 408:
    return "request body timeout";
  case 413:
    return "content too large";
  default: // 503
    return "no memory for the request";
  }
}
} // namespace detail

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
auto server<Socket, Timers, Handler, Frames>::object_of([[maybe_unused]] run& r) noexcept -> whose {
  if constexpr (one_each)
    return &*r.own.object;
  else
    return {};
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
auto server<Socket, Timers, Handler, Frames>::handler_of([[maybe_unused]] whose request) noexcept
    -> one& {
  if constexpr (one_each)
    return *request;
  else
    return *h_;
}

// The request's object; false, counted in handler_failures, when its constructor threw.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
bool server<Socket, Timers, Handler, Frames>::make_one(session& s, run& r) noexcept {
  static_assert(std::is_constructible_v<one, Handler&, const session&> ||
                    std::is_constructible_v<one, Handler&>,
                "a handler's for_one is made from the handler, or from it and the connection: "
                "for_one(Handler&), for_one(Handler&, const auto& connection)");
  try {
    if constexpr (std::is_constructible_v<one, Handler&, const session&>)
      r.own.object.emplace(*h_, static_cast<const session&>(s));
    else
      r.own.object.emplace(*h_);
    return true;
  } catch (...) {
    ++stats_->handler_failures;
    return false;
  }
}

// Whether a mixed handler that pulls no bodies wants this request whole, asked of an object that
// goes again: a request that waits for its body holds none. False when its constructor threw,
// which the one that serves the request finds again, and answers.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
bool server<Socket, Timers, Handler, Frames>::awaits_whole(
    session& s, const http::request_head& head) noexcept {
  try {
    if constexpr (std::is_constructible_v<one, Handler&, const session&>) {
      const one asked(*h_, static_cast<const session&>(s));
      return !asked.streams(head);
    } else {
      const one asked(*h_);
      return !asked.streams(head);
    }
  } catch (...) {
    return false;
  }
}

// The handler of `r` has returned: the request goes, now or once QUIC has its response.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::returned(run& r) noexcept {
  session& s = *r.owner;
  if (!s.live || s.h3.pending_output(r.id) == 0)
    return drop_run(r);
  r.own.returned = true;
  s.written.waiting.push_back(r);
}

// Something happened on the stream `id`: gives back its request if it waited for that.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::drop_written(session& s,
                                                           quic::stream_id id) noexcept {
  if (s.written.waiting.empty())
    return;
  if (run* const r = s.runs.find(id);
      r != nullptr && r->own.returned && s.h3.pending_output(id) == 0)
    drop_run(*r);
}

// The same for all that wait.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::drop_written(session& s) noexcept {
  for (run& r : s.written.waiting)
    if (!s.live || s.h3.pending_output(r.id) == 0)
      drop_run(r);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::stop_streams(session& s) noexcept {
  s.runs.for_each([](run& r) {
    if (r.own.streams && r.stop != nullptr)
      r.stop->request_cancel();
  });
}

// refuse() for a request with a run: with the handler's words, if it has them and there is a
// buffer.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
void server<Socket, Timers, Handler, Frames>::refuse_run(run& r, std::uint16_t status) noexcept {
  if constexpr (http::refusing_handler<one>) {
    vtr::lease page = responses_->try_acquire();
    if (!page.empty()) {
      response rs(page, responses_, memory_);
      rs.status = status;
      std::string_view why = detail::why_refused(status);
      if constexpr (pulled)
        if (status == 503 && r.pull.stopped)
          why = "the server is stopping";
      handler_of(object_of(r))
          .refusal_response(r.taken ? nullptr : r.owner->h3.request_head(r.id), why, rs);
      // Neither is this answer's to send.
      if (rs.take_forwarded() || !http::detail::refuses(rs.status))
        rs.status = status;
      return answer(*r.owner, r.id, rs, page);
    }
  }
  refuse(*r.owner, r.id, status);
}

template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
vtr::task<void> server<Socket, Timers, Handler, Frames>::serve(quic::endpoint& ep,
                                                               io::cancel_token ending,
                                                               io::cancel_token stop)
  requires handler_for_each<Handler>
{
  watch_stop(ep, ending);
  {
    io::linked_cancel_source handlers(stop); // each handler's stop is linked to it
    stop_ = handlers.token();
    turn t{this};
    co_await driver_.serve(ep, t, drive_.token());
    handlers.source().request_cancel();
    end_serve();
    co_await all_ended{this};
  }
  stop_ = drive_.token();
}

// The same but for its turn. No common function: that would be one more frame for each server.
template <io::datagram_socket Socket, io::timer_service Timers, class Handler, class Frames>
template <class Watch>
vtr::task<void> server<Socket, Timers, Handler, Frames>::serve(quic::endpoint& ep,
                                                               io::cancel_token ending,
                                                               io::cancel_token stop, Watch& watch)
  requires handler_for_each<Handler>
{
  watch_stop(ep, ending);
  {
    io::linked_cancel_source handlers(stop);
    stop_ = handlers.token();
    watched_turn<Watch> t{this, &watch};
    co_await driver_.serve(ep, t, drive_.token());
    handlers.source().request_cancel();
    end_serve();
    co_await all_ended{this};
  }
  stop_ = drive_.token();
}

} // namespace vtr::http3

// Server-sent events routes (decision 0117 items 2, 3, 5 and 6): `web::events<"/log", fn>`
// answers a GET to its path with an event stream (`text/event-stream`, WHATWG HTML 9.2),
// written by `fn` through an event_writer for as long as the client listens:
//
//   vtr::task<void> log_stream(web::event_writer& events, log_hub& hub);
//   using api = web::routes<web::get<"/", hello>, web::events<"/log", log_stream>>;
//
// `fn` is `vtr::task<void>(web::event_writer&, State&...)`: after the writer, each
// parameter is one of the router's state objects, bound by its type, or
// `const http::request_head&`, the request's head (its fields, a reconnecting client's
// Last-Event-ID among them), valid until `fn` returns. The path is literal
// (no capture) and the route takes no predicates. A router whose table holds an events
// route is http's mixed handler (http::mixed_handler): the server asks it per request,
// and only a GET or HEAD whose target's path is an events route's, as written, takes the
// streaming path; every other request is routed as before (a POST to the path is 405
// with Allow: GET, HEAD). A table without one has none of this: the router compiles as
// before (web_footprint_unused forbids event_writer).
//
// The response (item 3): 200, `Content-Type: text/event-stream`, `Cache-Control: no-cache`
// and no length: chunked on HTTP/1.1, close-delimited on HTTP/1.0, DATA frames on HTTP/2.
// Its head goes out before `fn` is called, so the client's EventSource opens at once; a
// HEAD gets the head alone and `fn` is not called. Returning from `fn` ends the response
// (the last chunk, END_STREAM). What `fn` throws is the server's handler failure (decision
// 0096 item 19): after the head, the stream is reset.
//
// Back-pressure (item 5): each send formats its event into the response's buffer and the connection
// has taken it before its await ends, so the server holds at most one response buffer for the
// stream whatever the client's pace. A producer that must not wait (a logger) puts a bounded queue
// of its own in front of the writer.
//
// When an event leaves: behind the handlers that are ready too (io::write), so at once when
// there are none, and together with theirs when one change wakes many. A handler that computes
// for long afterwards, without waiting for anything, keeps it back for as long: flush() before.
//
// Cancellation (item 6): stop() is requested when the client goes (HTTP/1.1: its peer
// closes or resets while `fn` waits; HTTP/2: the stream's RST_STREAM or the connection's
// end) and when the server stops. `fn` awaits its source with that token, so an idle stream
// ends when its client does; a send after the client went returns false.
//
// Frames: each send is one coroutine frame from vtr::task's allocation (vtr/coro/frame.hpp),
// alive until its await ends; `fn`'s own frame is the server's streaming handler's.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/web/event_format.hpp>
#include <vtr/web/results.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web/routes.hpp>

namespace vtr::web {

namespace event_detail {

// The pieces an event, a comment or a retry line is written as, one after another: up to
// three fields, each as lines led by its name (put_lines' rule: split at LF, CR or CRLF,
// each line ended by LF), then the dispatching LF for an event.
class pieces {
public:
  static pieces of(const server_event& event) noexcept {
    pieces p;
    if (!event.name.empty())
      p.add("event:", event.name);
    if (event.id)
      p.add("id:", *event.id);
    p.add("data:", event.data);
    p.dispatch_ = true;
    return p;
  }
  static pieces comment(std::string_view text) noexcept {
    pieces p;
    p.add(":", text);
    return p;
  }
  static pieces retry(std::uint32_t ms) noexcept {
    pieces p;
    std::size_t count = 0;
    char reversed[10];
    do {
      reversed[count++] = static_cast<char>('0' + ms % 10);
      ms /= 10;
    } while (ms != 0);
    for (std::size_t i = 0; i < count; ++i)
      p.digits_[i] = reversed[count - 1 - i];
    p.add("retry:", {p.digits_, count});
    return p;
  }
  pieces(const pieces& other) noexcept { *this = other; }
  // A copy's retry digits are its own.
  pieces& operator=(const pieces& other) noexcept {
    for (std::size_t i = 0; i < sizeof digits_; ++i)
      digits_[i] = other.digits_[i];
    count_ = other.count_;
    at_ = other.at_;
    step_ = other.step_;
    dispatch_ = other.dispatch_;
    line_ = other.line_;
    for (unsigned i = 0; i < count_; ++i) {
      parts_[i] = other.parts_[i];
      if (other.parts_[i].text.data() == other.digits_)
        parts_[i].text = {digits_, other.parts_[i].text.size()};
    }
    return *this;
  }

  // The next piece into `out`; false after the last.
  bool next(std::string_view& out) noexcept {
    for (;;) {
      if (at_ == count_) {
        if (!dispatch_)
          return false;
        dispatch_ = false;
        out = "\n";
        return true;
      }
      part& p = parts_[at_];
      switch (step_) {
      case 0: // the line's field name
        line_ = split_line(p.text);
        out = p.field;
        step_ = 1;
        return true;
      case 1: // the line's text, when it has any
        step_ = 2;
        if (line_.length == 0)
          continue;
        out = p.text.substr(0, line_.length);
        return true;
      default: // its LF; then the next line, or the next field
        out = "\n";
        step_ = 0;
        if (line_.end == 0)
          ++at_;
        else
          p.text.remove_prefix(line_.length + line_.end);
        return true;
      }
    }
  }

private:
  struct part {
    std::string_view field, text;
  };
  pieces() noexcept = default;
  void add(std::string_view field, std::string_view text) noexcept {
    parts_[count_++] = {field, text};
  }

  part parts_[3]{};
  char digits_[10]{}; // a retry's milliseconds, which parts_ names
  unsigned count_ = 0, at_ = 0;
  unsigned step_ = 0;     // in the current line: 0 its field next, 1 its text, 2 its LF
  bool dispatch_ = false; // an event: a blank line after the fields
  line_split line_{};     // the current line of parts_[at_]
};

} // namespace event_detail

// What an events route's handler writes its stream with (the header comment). Made by the
// router over the server's response_stream for one request, which it must not outlive.
class event_writer {
public:
  using for_one_core = void; // it writes to the connection
  // Over a server's response_stream (http's or http2's), which must outlive the writer.
  template <class Out>
  explicit event_writer(Out& out) noexcept : out_(&out), ops_(&ops_for<Out>) {}
  event_writer(const event_writer&) = delete;
  event_writer& operator=(const event_writer&) = delete;

  // Sends one event and waits until the connection has taken it: true, or false once the
  // client went (or the connection failed). It leaves behind the other handlers that are ready
  // (the header comment). The event's views must stay valid until the await ends.
  // Throws: `invalid_argument` when its name or id would start a line, before anything is
  // written (event_size).
  vtr::task<bool> send(const server_event& event) {
    (void)event_size(event);
    return ops_->send(out_, event_detail::pieces::of(event));
  }
  // Sends `events` in order as one piece, so a burst holds one response buffer rather than one
  // per event, and waits until they are taken: as send does. Their views, and the span, must
  // stay valid until the await ends.
  // Throws: `invalid_argument` when an event's name or id would start a line, before
  // anything is written (event_size).
  vtr::task<bool> send(std::span<const server_event> events) {
    for (const server_event& event : events)
      (void)event_size(event);
    return ops_->send_all(out_, events, io::write);
  }
  // Sends `text` as a comment (a keep-alive the client ignores), as send does.
  vtr::task<bool> comment(std::string_view text) {
    return ops_->send(out_, event_detail::pieces::comment(text));
  }
  // Sends `retry:` and `ms`, the client's reconnection time, as send does.
  vtr::task<bool> retry(std::uint32_t ms) {
    return ops_->send(out_, event_detail::pieces::retry(ms));
  }
  // What was sent before leaves now, before the handlers that are ready: for who computes for
  // long next. When it says true the bytes have gone, over HTTP/3 as soon as the handler waits.
  vtr::task<bool> flush() { return ops_->send_all(out_, {}, io::flush); }
  // Requested when the client goes or the server stops (the header comment).
  [[nodiscard]] io::cancel_token stop() const noexcept { return ops_->stop(out_); }

private:
  struct ops {
    vtr::task<bool> (*send)(void* out, event_detail::pieces what);
    // Flushes too, with no events: a function of its own would be in every program with a stream.
    vtr::task<bool> (*send_all)(void* out, std::span<const server_event> events,
                                io::write_level level);
    io::cancel_token (*stop)(const void* out) noexcept;
  };
  // Writes every piece into the response, then says that nothing follows for now: one call
  // site of each (each a frame of Out's).
  template <class Out>
  static vtr::task<bool> send_to(void* out, event_detail::pieces what) {
    Out& to = *static_cast<Out*>(out);
    std::string_view piece;
    while (what.next(piece))
      if (!co_await to.write(piece))
        co_return false;
    co_return co_await to.write(std::string_view(), io::write);
  }
  // Writes each event's pieces, and says once when they shall leave.
  template <class Out>
  static vtr::task<bool> send_all_to(void* out, std::span<const server_event> events,
                                     io::write_level level) {
    Out& to = *static_cast<Out*>(out);
    std::string_view piece;
    for (const server_event& event : events) {
      event_detail::pieces what = event_detail::pieces::of(event);
      while (what.next(piece))
        if (!co_await to.write(piece))
          co_return false;
    }
    co_return co_await to.write(std::string_view(), level);
  }
  template <class Out>
  static io::cancel_token stop_of(const void* out) noexcept {
    return static_cast<const Out*>(out)->stop();
  }
  template <class Out>
  static constexpr ops ops_for{&send_to<Out>, &send_all_to<Out>, &stop_of<Out>};

  void* out_;
  const ops* ops_;
};

namespace detail {
// The handler an events route stands in the table with (so its path is matched, and a
// request with another method refused, as any route's): never called for a request the
// router streams; a request it is called for (the path spelled another way, with an
// escape) is 404.
template <auto Fn>
struct event_route {
  static constexpr auto stream = Fn;
  not_found_t operator()() const noexcept { return {}; }
};
} // namespace detail

// An events route: a GET (and HEAD) to `Path` streamed by `Fn` (the header comment).
template <fixed_string Path, auto Fn>
using events = route<"GET", Path, detail::event_route<Fn>{}>;

} // namespace vtr::web

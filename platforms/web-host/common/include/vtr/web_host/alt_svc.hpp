// The hosts' Alt-Svc announcements (decision 0108 item 17; RFC 7838 3): the field sets a host with
// web::h3 or web::h2 puts on its responses, and the handler wrapper that gives a server one
// (http::fielded_handler). On TCP at the HTTPS port: `h3=":PORT"; ma=86400`, which an HTTP/2
// connection there also sends in an ALTSVC frame on stream 0 (RFC 7838 4, for the first
// request's origin: h3_announced_handler, http2::alt_svc_handler). On the plain port:
// every TLS alternative the host serves, `h3=":PORT"; ma=86400`, then with web::h2
// `h2=":PORT"; ma=86400`. Over HTTP/3: none. PORT is the HTTPS port the host listens on, so a host
// never announces a version it does not serve. A host with web::h2 and no web::h3 announces
// `h2=":PORT"; ma=86400` on the plain port alone (h2_alt_svc, serve_announcing_h2); one with
// neither announces nothing. Included by <vtr/web_host/https_h3.hpp> and by each host's HTTPS part;
// a host whose set has neither web::h2 nor web::h3 instantiates none of it.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/handler.hpp>
#include <vtr/http/prepared.hpp>

namespace vtr::web_host {

// The two prepared sets (the header comment), built once at start into storage of their
// own; neither copied nor moved (the views point into it).
class alt_svc {
public:
  // "Alt-Svc: " and two alternatives of `h3=":65535"; ma=86400` with ", " between, CR LF.
  static constexpr std::size_t image_bytes = 96;

  // The sets for an HTTPS port `port`, with HTTP/2 among the alternatives when `h2`.
  // Panics if a set does not prepare (it cannot: the values are fixed but for the port).
  alt_svc(std::uint16_t port, bool h2) noexcept {
    value_text one{}, both{};
    const std::string_view h3_value = alternative(one, "h3", port, {});
    tls_ = prepared(tls_image_, h3_value);
    plain_ = prepared(plain_image_, h2 ? alternative(both, "h2", port, h3_value) : h3_value);
    constexpr std::string_view name = "Alt-Svc: ";
    VTR_ASSERT(tls_.image.substr(0, name.size()) == name);
    h3_ = tls_.image.substr(name.size(), h3_value.size()); // the value, in tls_image_
  }
  alt_svc(const alt_svc&) = delete;
  alt_svc& operator=(const alt_svc&) = delete;

  // On TCP at the HTTPS port: HTTP/3 alone.
  [[nodiscard]] const http::prepared_view& tls() const noexcept { return tls_; }
  // On the plain port: every TLS alternative.
  [[nodiscard]] const http::prepared_view& plain() const noexcept { return plain_; }
  // The TLS set's field value alone, for HTTP/2's ALTSVC frame (h3_announced_handler).
  [[nodiscard]] std::string_view h3_value() const noexcept { return h3_; }

private:
  friend class h2_alt_svc;

  // A field value: two alternatives of at most `h3=":65535"; ma=86400` (21 octets) and
  // ", " between them.
  using value_text = std::array<char, 2 * 21 + 2>;

  // `before`, then (after ", " when `before` is not empty) `id=":port"; ma=86400`, in `out`
  // (which `before` is not in).
  static std::string_view alternative(value_text& out, std::string_view id, std::uint16_t port,
                                      std::string_view before) noexcept {
    std::size_t at = 0;
    auto put = [&](std::string_view part) {
      VTR_ASSERT(at + part.size() <= out.size());
      for (char c : part)
        out[at++] = c;
    };
    put(before);
    if (!before.empty())
      put(", ");
    put(id);
    put("=\":");
    char digits[5];
    std::size_t count = 0;
    for (unsigned v = port; count == 0 || v != 0; v /= 10)
      digits[count++] = static_cast<char>('0' + v % 10);
    while (count != 0) {
      const char digit = digits[--count];
      put({&digit, 1});
    }
    put("\"; ma=86400");
    return {out.data(), at};
  }
  template <std::size_t N>
  static http::prepared_view prepared(std::array<char, N>& image, std::string_view value) noexcept {
    const http::field field[] = {{"Alt-Svc", value}};
    const auto set = http::prepare_into(field, image);
    if (!set)
      vtr::panic("web host: the Alt-Svc set does not prepare");
    return *set;
  }

  std::array<char, image_bytes> tls_image_{}, plain_image_{};
  http::prepared_view tls_, plain_;
  std::string_view h3_; // tls_'s field value
};

class connection_watch; // <vtr/web_host/delivery.hpp>

// `Handler` with `fields` on every response (http::fielded_handler); it answers, streams,
// pulls and fails as `Handler` does. Both must outlive it. `Handler` puts none of its own. A
// handler that makes copies for the connections the event log follows (logged_handler's
// with_connection) is held as a copy, so this makes such copies too; any other by pointer.
template <class Handler>
class announced_handler {
  static_assert(!http::fielded_handler<Handler>, "the host's fields replace none of the handler's");
  static constexpr bool follows = requires(const Handler& h, connection_watch& conn) {
    { h.with_connection(conn) } -> std::same_as<Handler>;
  };

public:
  announced_handler(Handler& handler, const http::prepared_view& fields) noexcept
      : handler_(held_of(handler)), fields_(&fields) {}

  static constexpr bool pulls_body = http::pulling_handler<Handler>;
  using prepared_heads = http::heads_of_t<Handler>;

  // Answers as `Handler` does, in each form it has (with the peer, http::peer_handler).
  template <class... Args>
    requires requires(Handler& h, Args&&... args) { h(std::forward<Args>(args)...); }
  decltype(auto) operator()(Args&&... args) {
    return inner()(std::forward<Args>(args)...);
  }
  bool streams(const http::request_head& head) const noexcept
    requires(http::mixed_handler<Handler>)
  {
    return inner().streams(head);
  }
  // Streams as `Handler` does, in each form it has (with the peer,
  // http::peer_streaming_handler).
  template <class Body, class Out, class... Peer>
    requires requires(Handler& h, const http::request_head& head, Body& body, Out& out,
                      const Peer&... peer) { h.stream(head, body, out, peer...); }
  vtr::task<void> stream(const http::request_head& head, Body& body, Out& out,
                         const Peer&... peer) {
    return inner().stream(head, body, out, peer...);
  }
  void on_failure(const http::request_head& head, const std::exception* thrown) noexcept
    requires requires(Handler& h) { h.on_failure(head, thrown); }
  {
    inner().on_failure(head, thrown);
  }
  void failure_response(const http::request_head& head, const std::exception* thrown,
                        http::response& rs) noexcept
    requires requires(Handler& h) { h.failure_response(head, thrown, rs); }
  {
    inner().failure_response(head, thrown, rs);
  }
  void refusal_response(const http::request_head* head, std::string_view why,
                        http::response& rs) noexcept
    requires(http::refusing_handler<Handler>)
  {
    inner().refusal_response(head, why, rs);
  }
  [[nodiscard]] auto unix_time() const noexcept
    requires requires(const Handler& h) { h.unix_time(); }
  {
    return inner().unix_time();
  }
  [[nodiscard]] http::prepared_view always_fields() const noexcept { return *fields_; }
  // A copy for one connection the event log follows (`Handler`'s with_connection copy in
  // it); `conn` must outlive it.
  [[nodiscard]] announced_handler with_connection(connection_watch& conn) const noexcept
    requires follows
  {
    announced_handler copy = *this;
    copy.handler_ = handler_.with_connection(conn);
    return copy;
  }
  // The HTTP/1.1 server's hook, passed on (logged_handler::response_written).
  void response_written() noexcept
    requires requires(Handler& h) { h.response_written(); }
  {
    inner().response_written();
  }
  // The HTTP/2 server's hooks, passed on (logged_handler::stream_started, response_written,
  // window_waiting).
  void stream_started(std::uint32_t stream) noexcept
    requires requires(Handler& h) { h.stream_started(stream); }
  {
    inner().stream_started(stream);
  }
  void response_written(std::uint32_t stream) noexcept
    requires requires(Handler& h) { h.response_written(stream); }
  {
    inner().response_written(stream);
  }
  template <class Wait>
  void window_waiting(std::uint32_t stream, const Wait& wait) noexcept
    requires requires(Handler& h) { h.window_waiting(stream, wait); }
  {
    inner().window_waiting(stream, wait);
  }
  void window_waited(std::uint32_t stream) noexcept
    requires requires(Handler& h) { h.window_waited(stream); }
  {
    inner().window_waited(stream);
  }

private:
  using held_type = std::conditional_t<follows, Handler, Handler*>;
  static held_type held_of(Handler& handler) noexcept {
    if constexpr (follows)
      return handler;
    else
      return &handler;
  }
  Handler& inner() noexcept {
    if constexpr (follows)
      return handler_;
    else
      return *handler_;
  }
  const Handler& inner() const noexcept {
    if constexpr (follows)
      return handler_;
    else
      return *handler_;
  }

  held_type handler_; // the handler, or a copy of it when it follows connections
  const http::prepared_view* fields_;
};

// announced_handler on TCP at the HTTPS port of a host with web::h3: an HTTP/2 connection
// there also sends `value` (alt_svc::h3_value; empty when HTTP/3 is not served: nothing) in
// an ALTSVC frame (http2::alt_svc_handler, RFC 7838 4); HTTP/1.1 has the field alone. The
// text `value` views must outlive it, as the arguments announced_handler keeps.
template <class Handler>
class h3_announced_handler : public announced_handler<Handler> {
public:
  h3_announced_handler(Handler& handler, const http::prepared_view& fields,
                       std::string_view value) noexcept
      : announced_handler<Handler>(handler, fields), value_(value) {}

  [[nodiscard]] std::string_view alt_svc() const noexcept { return value_; }
  // announced_handler's, keeping `value`.
  [[nodiscard]] h3_announced_handler with_connection(connection_watch& conn) const noexcept
    requires requires(const announced_handler<Handler>& base) { base.with_connection(conn); }
  {
    h3_announced_handler copy = *this;
    static_cast<announced_handler<Handler>&>(copy) =
        announced_handler<Handler>::with_connection(conn);
    return copy;
  }

private:
  std::string_view value_;
};

// The plain port's set of a host with web::h2 and no web::h3 (the header comment), built
// once into storage of its own; neither copied nor moved (the view points into it).
class h2_alt_svc {
public:
  // "Alt-Svc: " and `h2=":65535"; ma=86400`, CR LF.
  static constexpr std::size_t image_bytes = 48;

  explicit h2_alt_svc(std::uint16_t port) noexcept {
    alt_svc::value_text text{};
    plain_ = alt_svc::prepared(image_, alt_svc::alternative(text, "h2", port, {}));
  }
  h2_alt_svc(const h2_alt_svc&) = delete;
  h2_alt_svc& operator=(const h2_alt_svc&) = delete;

  [[nodiscard]] const http::prepared_view& plain() const noexcept { return plain_; }

private:
  std::array<char, image_bytes> image_{};
  http::prepared_view plain_;
};

// Runs `tcp` (https_server) on `plain` and `secure` as its serve does, the plain port's
// responses announcing HTTP/2 at `secure`'s port (h2_alt_svc) and the TLS port's nothing,
// for a host with web::h2 and no web::h3. The arguments are https_server::serve's and must
// outlive the call.
template <class Server, class Plain, class Secure, class Timers, class Spawner, class Pool,
          class Handler, class Config, class Stats, class Stop, class Frames, class Memory>
vtr::task<void> serve_announcing_h2(Server& tcp, Plain& plain, Secure& secure, Timers& timers,
                                    Spawner& sp, Pool& cp, Pool& rp, Handler& handler,
                                    const Config& cfg, Stats& st, Stop stop, Frames& frames,
                                    Memory& memory) {
  const h2_alt_svc alt(secure.local_endpoint().port());
  announced_handler<Handler> on_plain(handler, alt.plain());
  co_await tcp.serve(plain, secure, timers, sp, cp, rp, on_plain, handler, cfg, st, stop, frames,
                     memory);
}

} // namespace vtr::web_host

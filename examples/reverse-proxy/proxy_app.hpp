// The reverse-proxy composition, generic over how it connects upstream (a Connector:
// `stream_type` and a call returning an awaitable io::result<stream_type>) and the timers:
// the io_uring proxy (proxy.cpp) and its simulated twin on the native stack (sim.cpp) run
// this code. Bodies are forwarded in pieces without an intermediate copy: a request body
// piece is borrowed from the server's connection buffer and sent from there
// (write_borrowed), a response body piece is borrowed from the client's buffer and sent
// from there.
#pragma once

#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/client.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/address.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace proxy_app {

// Fields that describe one connection, not the message (RFC 9110 7.6.1), and those the
// client writes itself: not forwarded.
inline bool hop_by_hop(std::string_view name) {
  for (std::string_view h : {"Connection", "Keep-Alive", "Proxy-Connection", "TE", "Trailer",
                             "Transfer-Encoding", "Upgrade", "Content-Length", "Host"})
    if (vtr::http::iequal(name, h))
      return true;
  return false;
}

// What the proxy's own server writes in a response head: not copied from upstream (a
// second Date or Server, a second Content-Type).
inline bool written_by_server(std::string_view name) {
  for (std::string_view h : {"Date", "Server", "Content-Type"})
    if (vtr::http::iequal(name, h))
      return true;
  return false;
}

// Named in a message's Connection field: also hop-by-hop (RFC 9110 7.6.1).
inline bool listed_in_connection(std::span<const vtr::http::field> fields, std::string_view name) {
  for (const vtr::http::field& f : fields) {
    if (!vtr::http::iequal(f.name, "Connection"))
      continue;
    std::string_view v = f.value;
    while (!v.empty()) {
      const auto comma = v.find(',');
      std::string_view token = v.substr(0, comma);
      while (!token.empty() && (token.front() == ' ' || token.front() == '\t'))
        token.remove_prefix(1);
      while (!token.empty() && (token.back() == ' ' || token.back() == '\t'))
        token.remove_suffix(1);
      if (vtr::http::iequal(token, name))
        return true;
      v = comma == std::string_view::npos ? std::string_view{} : v.substr(comma + 1);
    }
  }
  return false;
}

template <class Connector, class Timers>
struct proxy_handler {
  using client_t = vtr::http::client<typename Connector::stream_type, Timers>;
  Connector connect;
  Timers* ex;
  vtr::buffer_pool* pool; // the client's buffers
  vtr::io::ipv4_endpoint upstream;
  vtr::http::client_config cfg{};
  vtr::http::client_stats stats{};
  std::uint64_t forwarded_pieces = 0;
  std::uint64_t finish_failures = 0; // responses whose end failed (the connection closed)
  // How long a connection to the upstream may take: one toward an upstream that drops
  // SYNs would otherwise hold a server connection for every SYN retry (M3 review M3N-5).
  vtr::time::duration connect_timeout = vtr::time::seconds(10);
  std::uint64_t connect_timeouts = 0; // connects ended by connect_timeout (or no timer)

  template <class Out>
  static vtr::task<void> bad_gateway(Out& out, const char* why) {
    out.status = 502;
    out.close = true;
    (void)co_await out.write(why);
  }

  // A connection to the upstream within connect_timeout.
  vtr::task<vtr::io::result<typename Connector::stream_type>> connect_upstream() {
    vtr::io::cancel_source src;
    typename Timers::deadline dl(*ex, src, ex->now() + connect_timeout);
    auto s = co_await connect(upstream, src.token());
    if (!s && src.token().requested())
      ++connect_timeouts;
    co_return s;
  }

  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& h, Body& body, Out& out) {
    auto s = co_await connect_upstream();
    if (!s) {
      co_await bad_gateway(out, "upstream unreachable\n");
      co_return;
    }
    client_t c(*s, *ex, *pool, cfg, stats);
    if (!c.begin(h.method, h.target, h.host)) {
      co_await bad_gateway(out, "request not forwardable\n");
      co_return;
    }
    for (const vtr::http::field& f : h.all_fields()) {
      if (hop_by_hop(f.name) || listed_in_connection(h.all_fields(), f.name))
        continue;
      // Past the client's field limit or head size, the request is refused rather than
      // forwarded without some of its fields (Authorization, say).
      if (!c.add_field(f.name, f.value)) {
        co_await bad_gateway(out, "request fields not forwardable\n");
        co_return;
      }
    }
    // A gateway MUST add itself to Via on each inbound request (RFC 9110 7.6.3), after
    // any Via the request carried, with the protocol it was received with.
    if (!c.add_field("Via", h.version_minor == 0 ? "1.0 vtr-proxy" : "1.1 vtr-proxy")) {
      co_await bad_gateway(out, "request fields not forwardable\n");
      co_return;
    }
    if (h.body == vtr::http::framing::length)
      (void)c.set_content_length(h.content_length);
    for (;;) { // the request body, piece by piece from the connection buffer
      auto piece = co_await body.read();
      if (!piece) // the client of the proxy failed: nothing to answer
        co_return;
      if (piece->empty())
        break;
      ++forwarded_pieces;
      if (!co_await c.write_borrowed(*piece)) {
        co_await bad_gateway(out, "upstream failed\n");
        co_return;
      }
    }
    if (!co_await c.finish()) {
      co_await bad_gateway(out, "upstream failed\n");
      co_return;
    }
    // The upstream response's head and trailers: an arena of its own, alive until we return.
    vtr::alloc::arena_memory heap{}; // its pages from the heap
    vtr::alloc::arena arena(heap);
    auto head = co_await c.receive(arena);
    if (!head) {
      co_await bad_gateway(out, "bad upstream response\n");
      co_return;
    }
    // receive() skips interim responses but returns 101: the proxy forwards no upgraded
    // bytes and drops Upgrade, so a 101 would leave the client's connection read as HTTP
    // after a final-looking interim status (M3 review M3N-3).
    if ((*head)->status < 200) {
      co_await bad_gateway(out, "upstream switched protocols\n");
      co_return;
    }
    out.status = (*head)->status;
    // In the response's arena, alive until we return; dropped like any field
    // the upstream's Connection names (M3N-8).
    if (const auto ct = (*head)->find("Content-Type");
        !ct.empty() && !listed_in_connection((*head)->all_fields(), "Content-Type"))
      out.content_type = ct;
    // The end-to-end fields go on (RFC 9110 7.6.1: only hop-by-hop ones are dropped),
    // in the response's arena like the Content-Type. Past the response's field
    // room, the response is refused rather than forwarded without some (Set-Cookie, say).
    for (const vtr::http::field& f : (*head)->all_fields()) {
      if (hop_by_hop(f.name) || written_by_server(f.name) ||
          listed_in_connection((*head)->all_fields(), f.name))
        continue;
      if (!out.add_field(f.name, f.value)) {
        out.clear_fields();
        out.content_type = "text/plain; charset=utf-8";
        co_await bad_gateway(out, "response fields not forwardable\n");
        co_return;
      }
    }
    if ((*head)->body == vtr::http::response_framing::length)
      out.content_length = (*head)->content_length;
    // A response to HEAD has no body, but its Content-Length says what GET would send
    // (RFC 9110 9.3.2): forwarded as it is (the server does not hold HEAD to it).
    if (h.method == "HEAD" && !(*head)->find("Content-Length").empty())
      out.content_length = (*head)->content_length;
    for (;;) { // the response body, piece by piece from the client's buffer
      auto piece = co_await c.read();
      if (!piece) { // cut short: so is the response, length declared or chunked
        out.abort();
        s->close();
        co_return;
      }
      if (piece->empty())
        break;
      ++forwarded_pieces;
      if (!co_await out.write_borrowed(*piece))
        co_return;
    }
    // Finished here, while the borrowed fields are still in the client's buffer (a
    // response with no body has its head written by finish()).
    if (!co_await out.finish())
      ++finish_failures;
    s->close();
  }
};

// The origin of the self test: echoes uploads' sizes, and serves a 200 KB download.
struct origin_handler {
  std::uint64_t requests = 0;
  std::uint64_t hop_fields_seen = 0; // requests that arrived with an X-Hop field
  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& h, Body& body, Out& out) {
    ++requests;
    if (!h.find("X-Hop").empty())
      ++hop_fields_seen;
    std::uint64_t received = 0;
    for (;;) {
      auto piece = co_await body.read();
      if (!piece) // not the whole upload: the server answers, with a 503 when it is its stop
        co_return;
      if (piece->empty())
        break;
      received += piece->size();
    }
    if (h.target == "/fields") { // end-to-end fields the proxy must pass on
      (void)out.add_field("Cache-Control", "no-store");
      (void)out.add_field("X-Origin", "yes");
      (void)out.add_field("X-Via", h.find("Via")); // what the proxy said it was
    }
    if (h.target == "/big") {
      out.content_type = "application/octet-stream";
      out.content_length = 200000; // a HEAD gets it too, with no body (RFC 9110 9.3.2)
      static const std::string chunk(1000, 'd');
      for (int i = 0; i < 200; ++i)
        if (!co_await out.write(chunk))
          co_return;
      co_return;
    }
    char text[64];
    const int n = std::snprintf(text, sizeof text, "origin %.*s received %llu",
                                static_cast<int>(h.target.size()), h.target.data(),
                                static_cast<unsigned long long>(received));
    (void)co_await out.write(std::string_view(text, static_cast<std::size_t>(n)));
  }
};

// One request through `to` on a new connection; the body goes to `out`, the response's
// fields (one "Name: value" line each) to `fields` if given.
template <class Connector, class Timers>
vtr::task<bool> request(Connector connect, Timers& ex, vtr::buffer_pool& pool,
                        vtr::io::ipv4_endpoint to, std::string_view method, std::string_view target,
                        std::size_t upload, std::string* out, int* status,
                        std::string* fields = nullptr) {
  auto s = co_await connect(to);
  if (!s)
    co_return false;
  vtr::http::client_config cfg;
  vtr::http::client_stats stats;
  vtr::http::client<typename Connector::stream_type, Timers> c(*s, ex, pool, cfg, stats);
  if (!c.begin(method, target, "proxy.test"))
    co_return false;
  static const std::string payload(200000, 'u');
  if (upload && !co_await c.write_borrowed(std::as_bytes(std::span(payload.data(), upload))))
    co_return false;
  if (!co_await c.finish())
    co_return false;
  vtr::alloc::arena_memory heap{};
  vtr::alloc::arena arena(heap); // the response's head, over heap pages
  auto head = co_await c.receive(arena);
  if (!head)
    co_return false;
  *status = (*head)->status;
  if (fields)
    for (const vtr::http::field& f : (*head)->all_fields())
      *fields += std::string(f.name) + ": " + std::string(f.value) + "\n";
  for (;;) {
    auto piece = co_await c.read();
    if (!piece)
      co_return false;
    if (piece->empty())
      break;
    out->append(reinterpret_cast<const char*>(piece->data()), piece->size());
  }
  s->close();
  co_return true;
}

// The self test through the proxy at `proxy`: a GET, a 100 KB upload, a 200 KB download,
// end-to-end fields, and a HEAD. *result is 0 when every answer is right.
template <class Connector, class Timers, class Handler>
vtr::task<void> self_test(Connector connect, Timers& ex, vtr::buffer_pool& pool,
                          vtr::io::ipv4_endpoint proxy, const Handler& p, int* result) {
  std::string a, b, c, d, e, df, ef;
  int sa = 0, sb = 0, sc = 0, sd = 0, se = 0;
  const bool ok = co_await request(connect, ex, pool, proxy, "GET", "/hello", 0, &a, &sa) &&
                  co_await request(connect, ex, pool, proxy, "POST", "/upload", 100000, &b, &sb) &&
                  co_await request(connect, ex, pool, proxy, "GET", "/big", 0, &c, &sc) &&
                  co_await request(connect, ex, pool, proxy, "GET", "/fields", 0, &d, &sd, &df) &&
                  co_await request(connect, ex, pool, proxy, "HEAD", "/big", 0, &e, &se, &ef);
  std::printf("%d %s\n%d %s\n%d %zu bytes; %llu pieces forwarded\n", sa, a.c_str(), sb, b.c_str(),
              sc, c.size(), static_cast<unsigned long long>(p.forwarded_pieces));
  std::printf("GET /fields %d:\n%sHEAD /big %d (%zu body bytes):\n%sfinish failures %llu\n", sd,
              df.c_str(), se, e.size(), ef.c_str(),
              static_cast<unsigned long long>(p.finish_failures));
  // End-to-end fields arrive once, with one Server and one Date (the proxy's); a HEAD
  // response says what GET would send, and ends without failing the proxy's connection.
  auto count = [](const std::string& s, const char* line) {
    std::size_t n = 0;
    for (auto at = s.find(line); at != std::string::npos; at = s.find(line, at + 1))
      n += at == 0 || s[at - 1] == '\n';
    return n;
  };
  const bool fields_ok = count(df, "X-Origin: yes\n") == 1 &&
                         count(df, "Cache-Control: no-store\n") == 1 &&
                         count(df, "X-Via: 1.1 vtr-proxy\n") == 1 && count(df, "Server: ") == 1 &&
                         count(df, "Date: ") <= 1 && count(df, "Content-Type: ") == 1;
  const bool head_ok = se == 200 && e.empty() && count(ef, "Content-Length: 200000\n") == 1 &&
                       p.finish_failures == 0;
  *result = ok && sa == 200 && a == "origin /hello received 0" && sb == 200 &&
                    b == "origin /upload received 100000" && sc == 200 &&
                    c == std::string(200000, 'd') && sd == 200 && fields_ok && head_ok
                ? 0
                : 1;
}

struct server_state {
  vtr::http::server_config cfg;
  vtr::http::server_stats stats;
};

} // namespace proxy_app

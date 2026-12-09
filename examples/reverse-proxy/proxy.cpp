// A reverse proxy on io_uring kernel sockets: an http::server whose streaming handler
// forwards each request to an upstream server with an http::client, and the response back.
// Bodies are forwarded in pieces without an intermediate copy: a request body piece is
// borrowed from the server's connection buffer and sent from there (write_borrowed), a
// response body piece is borrowed from the client's buffer and sent from there. Pieces
// small enough to share a send with others are coalesced into a send buffer instead.
//
//   reverse_proxy LISTEN_PORT UPSTREAM_ADDRESS UPSTREAM_PORT
//   reverse_proxy --self-test   an origin, the proxy and a client in this process: a GET,
//                               an upload of 100 KB and a 200 KB download through the proxy
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/http/client.hpp>
#include <vtr/http/server.hpp>
#include <vtr/uring/net.hpp>

using namespace vtr;
using client_t = http::client<uring::tcp_stream, exec::executor>;

namespace {
fixed_buffer_pool<16384, 32> conn_pool;   // the proxy's and origin's request buffers
fixed_buffer_pool<4096, 32> resp_pool;    // their response buffers
fixed_buffer_pool<16384, 32> client_pool; // the proxy's (and test's) client buffers

// Fields that describe one connection, not the message (RFC 9110 7.6.1), and those the
// client writes itself: not forwarded.
bool hop_by_hop(std::string_view name) {
  for (std::string_view h : {"Connection", "Keep-Alive", "Proxy-Connection", "TE", "Trailer",
                             "Transfer-Encoding", "Upgrade", "Content-Length", "Host"})
    if (http::iequal(name, h))
      return true;
  return false;
}

// Named in the request's Connection field: also hop-by-hop (RFC 9110 7.6.1).
bool listed_in_connection(const http::request_head& h, std::string_view name) {
  for (const http::field& f : h.all_fields()) {
    if (!http::iequal(f.name, "Connection"))
      continue;
    std::string_view v = f.value;
    while (!v.empty()) {
      const auto comma = v.find(',');
      std::string_view token = v.substr(0, comma);
      while (!token.empty() && (token.front() == ' ' || token.front() == '\t'))
        token.remove_prefix(1);
      while (!token.empty() && (token.back() == ' ' || token.back() == '\t'))
        token.remove_suffix(1);
      if (http::iequal(token, name))
        return true;
      v = comma == std::string_view::npos ? std::string_view{} : v.substr(comma + 1);
    }
  }
  return false;
}

struct proxy_handler {
  uring::ring* ring;
  exec::executor* ex;
  io::ipv4_endpoint upstream;
  http::client_config cfg;
  http::client_stats stats;
  std::uint64_t forwarded_pieces = 0;

  template <class Out>
  static task<void> bad_gateway(Out& out, const char* why) {
    out.status = 502;
    out.close = true;
    (void)co_await out.write(why);
  }

  template <class Body, class Out>
  task<void> stream(const http::request_head& h, Body& body, Out& out) {
    auto s = co_await uring::connect(*ring, upstream);
    if (!s) {
      co_await bad_gateway(out, "upstream unreachable\n");
      co_return;
    }
    client_t c(*s, *ex, client_pool, cfg, stats);
    if (!c.begin(h.method, h.target, h.host)) {
      co_await bad_gateway(out, "request not forwardable\n");
      co_return;
    }
    for (const http::field& f : h.all_fields()) {
      if (hop_by_hop(f.name) || listed_in_connection(h, f.name))
        continue;
      // Past the client's field limit or head size, the request is refused rather than
      // forwarded without some of its fields (Authorization, say).
      if (!c.add_field(f.name, f.value)) {
        co_await bad_gateway(out, "request fields not forwardable\n");
        co_return;
      }
    }
    if (h.body == http::framing::length)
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
    auto head = co_await c.receive();
    if (!head) {
      co_await bad_gateway(out, "bad upstream response\n");
      co_return;
    }
    out.status = (*head)->status;
    if (const auto ct = (*head)->find("Content-Type"); !ct.empty())
      out.content_type = ct; // borrowed from the client's buffer, alive until we return
    if ((*head)->body == http::response_framing::length)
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
    // Finished here, while the borrowed Content-Type is still in the client's buffer (a
    // response with no body has its head written by finish()).
    (void)co_await out.finish();
    s->close();
  }
};

// The origin of the self test: echoes uploads' sizes, and serves a 200 KB download.
struct origin_handler {
  template <class Body, class Out>
  task<void> stream(const http::request_head& h, Body& body, Out& out) {
    std::uint64_t received = 0;
    for (;;) {
      auto piece = co_await body.read();
      if (!piece || piece->empty())
        break;
      received += piece->size();
    }
    if (h.target == "/big") {
      out.content_type = "application/octet-stream";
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

task<bool> request(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint to,
                   std::string_view method, std::string_view target, std::size_t upload,
                   std::string* out, int* status) {
  auto s = co_await uring::connect(ring, to);
  if (!s)
    co_return false;
  http::client_config cfg;
  http::client_stats stats;
  client_t c(*s, ex, client_pool, cfg, stats);
  if (!c.begin(method, target, "proxy.test"))
    co_return false;
  static const std::string payload(200000, 'u');
  if (upload && !co_await c.write_borrowed(std::as_bytes(std::span(payload.data(), upload))))
    co_return false;
  if (!co_await c.finish())
    co_return false;
  auto head = co_await c.receive();
  if (!head)
    co_return false;
  *status = (*head)->status;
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

task<void> self_test(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint proxy,
                     const proxy_handler& p, int* result) {
  std::string a, b, c;
  int sa = 0, sb = 0, sc = 0;
  const bool ok = co_await request(ring, ex, proxy, "GET", "/hello", 0, &a, &sa) &&
                  co_await request(ring, ex, proxy, "POST", "/upload", 100000, &b, &sb) &&
                  co_await request(ring, ex, proxy, "GET", "/big", 0, &c, &sc);
  std::printf("%d %s\n%d %s\n%d %zu bytes; %llu pieces forwarded\n", sa, a.c_str(), sb, b.c_str(),
              sc, c.size(), static_cast<unsigned long long>(p.forwarded_pieces));
  *result = ok && sa == 200 && a == "origin /hello received 0" && sb == 200 &&
                    b == "origin /upload received 100000" && sc == 200 &&
                    c == std::string(200000, 'd')
                ? 0
                : 1;
}

struct server_state {
  http::server_config cfg;
  http::server_stats stats;
};
} // namespace

int main(int argc, char** argv) {
  uring::sized_ring<> ring;
  if (!ring.init())
    return 2;
  uring::monotonic_clock clock;
  exec::fixed_executor<256> ex{time::clock_ref(clock)};
  const auto loopback = io::ipv4_address::from_octets(127, 0, 0, 1);
  const bool test = argc == 2 && std::strcmp(argv[1], "--self-test") == 0;
  if (!test && argc != 4) {
    std::fprintf(stderr, "usage: %s LISTEN_PORT UPSTREAM_ADDRESS UPSTREAM_PORT | --self-test\n",
                 argv[0]);
    return 2;
  }
  io::cancel_source stop;
  // The origin (self test only).
  origin_handler origin;
  server_state origin_state;
  origin_state.cfg.limits.max_body = 1 << 20;
  auto origin_l = uring::tcp_listener::listen(ring, {loopback, 0});
  if (!origin_l)
    return 2;
  io::ipv4_endpoint upstream = origin_l->local_endpoint();
  if (!test) {
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (std::sscanf(argv[2], "%u.%u.%u.%u", &a, &b, &c, &d) != 4)
      return 2;
    upstream = {
        io::ipv4_address::from_octets(static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b),
                                      static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(d)),
        static_cast<std::uint16_t>(std::atoi(argv[3]))};
  } else {
    ex.spawn(http::serve(*origin_l, ex, ex, conn_pool, resp_pool, origin, origin_state.cfg,
                         origin_state.stats, 8, stop.token()));
  }
  // The proxy.
  proxy_handler proxy{&ring, &ex, upstream, {}, {}};
  proxy.cfg.body_timeout = time::seconds(300); // an upstream body holds a connection this long
  server_state proxy_state;
  proxy_state.cfg.limits.max_body = 1 << 20;
  const auto port = test ? std::uint16_t{0} : static_cast<std::uint16_t>(std::atoi(argv[1]));
  auto proxy_l =
      uring::tcp_listener::listen(ring, {test ? loopback : io::ipv4_address::any(), port});
  if (!proxy_l)
    return 2;
  int result = 0;
  if (test) {
    ex.spawn(http::serve(*proxy_l, ex, ex, conn_pool, resp_pool, proxy, proxy_state.cfg,
                         proxy_state.stats, 8, stop.token()));
    exec::run(ex, self_test(ring, ex, proxy_l->local_endpoint(), proxy, &result), ring);
  } else {
    std::printf("proxying port %u\n", static_cast<unsigned>(proxy_l->local_endpoint().port()));
    std::fflush(stdout);
    exec::run(ex,
              http::serve(*proxy_l, ex, ex, conn_pool, resp_pool, proxy, proxy_state.cfg,
                          proxy_state.stats, 8, stop.token()),
              ring);
  }
  stop.request_cancel();
  exec::drain(ex, ring);
  return result;
}

// An HTTP/1.1 client on io_uring kernel sockets (http::client over uring::tcp_stream).
//
//   hosted_http_client ADDRESS PORT [PATH [HOST]]   GET http://ADDRESS:PORT/PATH, print the
//                                                   status line to stderr, the body to stdout
//   hosted_http_client --self-test                  serve on loopback in this process, fetch
//                                                   from it twice on one connection (the
//                                                   second with a body), check the answers
//
// The address is an IPv4 literal: name resolution is not part of this example.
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
fixed_buffer_pool<16384, 8> client_pool;
fixed_buffer_pool<16384, 8> conn_pool;
fixed_buffer_pool<4096, 8> resp_pool;

constexpr auto accept_any = http::prepare_request_fields(
    [] { return std::array{http::field{"Accept", "*/*"}, http::field{"User-Agent", "vtr"}}; });

// One request on `c`; the body goes to `out`. False on any failure.
task<bool> fetch(client_t& c, std::string_view method, std::string_view path, std::string_view host,
                 std::string_view body, std::string* out, int* status) {
  if (!c.begin(http::prepared_request{method, path, accept_any}, host))
    co_return false;
  if (!body.empty() && !co_await c.write(body))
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
      co_return true;
    out->append(reinterpret_cast<const char*>(piece->data()), piece->size());
  }
}

struct greeter {
  void operator()(const http::request& rq, http::response& rs) {
    rs.write("hello ");
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.path());
    rs.write(" ");
    rs.write_number(rq.body.size());
  }
};

// The server of the self test, in main()'s frame: its task outlives the client's.
struct origin {
  greeter g;
  http::server_config cfg;
  http::server_stats stats;
  io::cancel_source stop;
};

task<void> self_test(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint server,
                     const origin& o, int* result) {
  auto s = co_await uring::connect(ring, server);
  if (!s) {
    *result = 3;
    co_return;
  }
  http::client_config cfg;
  http::client_stats stats;
  client_t c(*s, ex, client_pool, cfg, stats);
  std::string a, b;
  int sa = 0, sb = 0;
  const bool ok = co_await fetch(c, "GET", "/first", "localhost", {}, &a, &sa) &&
                  co_await fetch(c, "POST", "/second", "localhost", "twelve bytes", &b, &sb);
  std::printf("%d %s\n%d %s\n", sa, a.c_str(), sb, b.c_str());
  *result = ok && sa == 200 && a == "hello GET /first 0" && sb == 200 &&
                    b == "hello POST /second 12" && o.stats.connections == 1
                ? 0
                : 1;
  s->close();
}

task<void> get_once(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint to,
                    std::string_view path, std::string_view host, int* result) {
  auto s = co_await uring::connect(ring, to);
  if (!s) {
    std::fprintf(stderr, "connect: %s\n", io::to_string(s.error()).data());
    *result = 1;
    co_return;
  }
  http::client_config cfg;
  http::client_stats stats;
  client_t c(*s, ex, client_pool, cfg, stats);
  std::string body;
  int status = 0;
  const bool ok = co_await fetch(c, "GET", path, host, {}, &body, &status);
  std::fprintf(stderr, "status %d\n", status);
  std::fwrite(body.data(), 1, body.size(), stdout);
  *result = ok ? 0 : 1;
}

bool parse_ipv4(const char* text, io::ipv4_address* out) {
  unsigned a = 0, b = 0, c = 0, d = 0;
  char tail = 0;
  if (std::sscanf(text, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4 || a > 255 || b > 255 ||
      c > 255 || d > 255)
    return false;
  *out = io::ipv4_address::from_octets(static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b),
                                       static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(d));
  return true;
}
} // namespace

int main(int argc, char** argv) {
  uring::sized_ring<> ring;
  if (!ring.init())
    return 2;
  uring::monotonic_clock clock;
  exec::fixed_executor<64> ex{time::clock_ref(clock)};
  int result = 1;
  if (argc == 2 && std::strcmp(argv[1], "--self-test") == 0) {
    auto l = uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
    if (!l)
      return 2;
    origin o;
    ex.spawn(http::serve(*l, ex, ex, conn_pool, resp_pool, o.g, o.cfg, o.stats, 4, o.stop.token()));
    exec::run(ex, self_test(ring, ex, l->local_endpoint(), o, &result), ring);
    o.stop.request_cancel(); // the server's tasks end before their state goes
    exec::drain(ex, ring);
    return result;
  }
  io::ipv4_address addr;
  if (argc < 3 || !parse_ipv4(argv[1], &addr)) {
    std::fprintf(stderr, "usage: %s ADDRESS PORT [PATH [HOST]] | --self-test\n", argv[0]);
    return 2;
  }
  const auto port = static_cast<std::uint16_t>(std::atoi(argv[2]));
  const char* path = argc > 3 ? argv[3] : "/";
  const char* host = argc > 4 ? argv[4] : argv[1];
  exec::run(ex, get_once(ring, ex, {addr, port}, path, host, &result), ring);
  exec::drain(ex, ring);
  return result;
}

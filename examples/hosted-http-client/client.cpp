// An HTTP/1.1 client on io_uring kernel sockets (http::client over uring::legacy::tcp_stream).
//
//   hosted_http_client ADDRESS PORT [PATH [HOST]]   GET http://ADDRESS:PORT/PATH, print the
//                                                   status line to stderr, the body to stdout
//   hosted_http_client --self-test                  serve on loopback in this process, fetch
//                                                   from it twice on one connection (the
//                                                   second with a body), check the answers
//
// The address is an IPv4 literal: name resolution is not part of this example. The fetch,
// the origin and the self test's exchange are client_app.hpp's, which the simulated twin
// (sim.cpp) runs on the native stack.
#include "client_app.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/uring/legacy.hpp>

using namespace vtr;
using client_t = http::client<uring::legacy::tcp_stream, exec::executor>;

namespace {
// From the system pages as they are used (decision 0113 item 7).
paged_buffer_pool<> client_pool{16384};
paged_buffer_pool<> conn_pool{16384};
paged_buffer_pool<> resp_pool{4096};

task<void> self_test(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint server,
                     const client_app::origin& o, int* result) {
  auto s = co_await uring::legacy::connect(ring, server);
  if (!s) {
    *result = 3;
    co_return;
  }
  client_app::exchange_result r;
  co_await client_app::exchange(*s, ex, client_pool, "twelve bytes", &r);
  std::printf("%d %s\n%d %s\n", r.first_status, r.first.c_str(), r.second_status, r.second.c_str());
  *result = r.ok && r.first_status == 200 && r.first == "hello GET /first 0" &&
                    r.second_status == 200 && r.second == "hello POST /second 12" &&
                    o.stats.connections == 1
                ? 0
                : 1;
  s->close();
}

task<void> get_once(uring::ring& ring, exec::executor& ex, io::ipv4_endpoint to,
                    std::string_view path, std::string_view host, int* result) {
  auto s = co_await uring::legacy::connect(ring, to);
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
  const bool ok = co_await client_app::fetch(c, "GET", path, host, {}, &body, &status);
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
  exec::executor ex{time::clock_ref(clock)};
  int result = 1;
  if (argc == 2 && std::strcmp(argv[1], "--self-test") == 0) {
    auto l = uring::legacy::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
    if (!l)
      return 2;
    client_app::origin o;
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

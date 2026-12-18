// The HTTP server end to end over io_uring loopback TCP, one keep-alive request at a time:
// on the byte-stream tcp_stream (today's path) against decision 0054's tcp_exchange_stream
// receiving through a buffer ring, seen by the unchanged server through
// io::stream_as_byte_stream (examples/exchange_listener.hpp). One operation is one request
// and its whole response; the client (a plain uring::tcp_stream in the same ring and loop)
// is the same in both, so its cost is in both counts.
//
// At exit it prints, per server, the ring's io_uring_enter calls and SQEs per request
// (stderr), and with VTR_HTTP_IDLE=1 the memory 32 idle keep-alive connections hold: heap
// bytes (mallinfo2), connection buffers and buffer-ring buffers, per connection.
#include "../examples/exchange_listener.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <optional>
#include <string_view>
#include <vtr/bench/bench.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/http/server.hpp>
#include <vtr/uring/legacy.hpp>

using namespace vtr;

namespace {

constexpr std::string_view request = "GET / HTTP/1.1\r\nHost: vtr.local\r\n\r\n";
constexpr unsigned idle_connections = 32;

struct hello {
  void operator()(const http::request& rq, http::response& rs) {
    rs.write("hello from vtr: ");
    rs.write(rq.method());
    rs.write(" ");
    rs.write(rq.path());
    rs.write("\n");
  }
};

enum class path { byte_stream, exchange };

const char* path_name(path p) {
  return p == path::byte_stream ? "tcp_stream" : "tcp_exchange_stream through the adapter";
}

// One server and one connected client, made at the first run and kept (never destroyed:
// the process exits with them).
struct fixture {
  path kind;
  uring::sized_ring<> ring;
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<16384, 64> conn_pool;
  fixed_buffer_pool<4096, 64> resp_pool;
  fixed_buffer_pool<4096, 64> receive_pool; // the buffer ring's
  fixed_buffer_pool<4096, 8> client_pool;
  std::optional<uring::buffer_ring> buffers;
  std::optional<uring::legacy::tcp_listener> plain;
  std::optional<http::examples::legacy_exchange_listener> exchange;
  hello handler;
  http::server_config cfg;
  http::server_stats stats;
  io::cancel_source stop;
  uring::tcp_stream client;
  std::size_t response_size = 0;
  std::uint64_t requests = 0;
  uring::ring_stats before{};

  // One connection for every run: the server never closes it for its request count.
  explicit fixture(path p) : kind(p) { cfg.max_requests_per_connection = 0xffffffffu; }
};

task<void> connect_client(fixture& f, io::ipv4_endpoint to) {
  auto made = co_await uring::connect(f.ring, to);
  VTR_ASSERT(made.has_value());
  f.client = std::move(*made);
}

// One request and its whole response; the first learns the response's size.
task<void> exchange_one(fixture& f) {
  lease out = f.client_pool.try_acquire();
  std::memcpy(out.append(static_cast<std::uint32_t>(request.size())).data(), request.data(),
              request.size());
  auto sent = co_await f.client.write(std::move(out));
  VTR_ASSERT(sent.status.has_value());
  std::size_t got = 0;
  while (f.response_size == 0 || got < f.response_size) {
    auto in = co_await f.client.read(f.client_pool.try_acquire());
    VTR_ASSERT(in.status.has_value() && *in.status > 0);
    if (f.response_size == 0) { // the head and the body arrive in one segment on loopback
      const std::string_view text(reinterpret_cast<const char*>(in.buffer.bytes().data()),
                                  in.buffer.size());
      const auto end = text.find("\r\n\r\n");
      const auto at = text.find("Content-Length: ");
      VTR_ASSERT(end != std::string_view::npos && at != std::string_view::npos);
      f.response_size = end + 4 + static_cast<std::size_t>(std::atoi(text.data() + at + 16));
    }
    got += *in.status;
  }
  VTR_ASSERT(got == f.response_size); // one request at a time: nothing of the next
}

task<void> exchanges(fixture& f, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i)
    co_await exchange_one(f);
}

void start(fixture& f) {
  VTR_ASSERT(f.ring.init().has_value());
  const io::ipv4_endpoint any{io::ipv4_address::from_octets(127, 0, 0, 1), 0};
  io::ipv4_endpoint at{};
  if (f.kind == path::byte_stream) {
    f.plain.emplace(*uring::legacy::listen(f.ring, any));
    at = f.plain->local_endpoint();
    f.ex.spawn(http::serve(*f.plain, f.ex, f.ex, f.conn_pool, f.resp_pool, f.handler, f.cfg,
                           f.stats, 64, f.stop.token()));
  } else {
    f.buffers.emplace(f.ring, f.receive_pool, uring::buffer_ring_config{.entries = 64});
    f.exchange.emplace(
        http::examples::exchange_listener(uring::tcp_listener::listen(f.ring, any), *f.buffers));
    at = f.exchange->local_endpoint();
    f.ex.spawn(http::serve(*f.exchange, f.ex, f.ex, f.conn_pool, f.resp_pool, f.handler, f.cfg,
                           f.stats, 64, f.stop.token()));
  }
  exec::run(f.ex, connect_client(f, at), f.ring);
  exec::run(f.ex, exchange_one(f), f.ring); // the response's size, and a warm connection
  f.before = f.ring.stats();
}

fixture* fixtures[2] = {};

fixture& get(path p) {
  fixture*& f = fixtures[static_cast<int>(p)];
  if (f == nullptr) {
    f = new fixture(p);
    start(*f);
  }
  return *f;
}

void run(path p, std::uint64_t n) {
  fixture& f = get(p);
  exec::run(f.ex, exchanges(f, n), f.ring);
  f.requests += n;
}

task<void> open_idle(fixture& f, io::ipv4_endpoint to, uring::tcp_stream* out) {
  auto made = co_await uring::connect(f.ring, to);
  VTR_ASSERT(made.has_value());
  *out = std::move(*made);
}

task<void> settle(fixture& f) {
  (void)co_await io::pause_until(f.ex, f.ex.now() + time::milliseconds(20), {});
}

// The memory idle keep-alive connections hold on the server: opened, served nothing, and
// left until each server connection waits in its first read.
void report_idle(path p) {
  fixture& f = get(p);
  const io::ipv4_endpoint at =
      p == path::byte_stream ? f.plain->local_endpoint() : f.exchange->local_endpoint();
  static uring::tcp_stream idle[idle_connections];
  const std::size_t heap_before = ::mallinfo2().uordblks;
  const std::uint32_t conn_before = f.conn_pool.available();
  const std::size_t slots_before = f.ring.table().in_use();
  const std::uint64_t active_before = f.stats.active;
  for (auto& s : idle)
    exec::run(f.ex, open_idle(f, at, &s), f.ring);
  // Until every connection is served, then a while more for each to reach its read.
  exec::event_loop(
      f.ex, [&] { return f.stats.active >= active_before + idle_connections; }, f.ring);
  exec::run(f.ex, settle(f), f.ring);
  const double heap = static_cast<double>(::mallinfo2().uordblks - heap_before);
  const double slots = static_cast<double>(f.ring.table().in_use() - slots_before);
  std::fprintf(stderr,
               "idle %s: %.0f heap bytes, %.2f connection buffers of %u bytes, %u buffer-ring "
               "buffers held by readers, %.2f ring slots (both ends), per connection (%u "
               "connections); the buffer ring holds %u buffers of %u bytes from its pool\n",
               path_name(p), heap / idle_connections,
               static_cast<double>(conn_before - f.conn_pool.available()) / idle_connections,
               f.conn_pool.buffer_size(), f.buffers ? f.buffers->stats().out : 0u,
               slots / idle_connections, idle_connections, f.buffers ? f.buffers->held() : 0u,
               f.receive_pool.buffer_size());
}

void report() {
  for (int i = 0; i < 2; ++i) {
    fixture* f = fixtures[i];
    if (f == nullptr || f->requests == 0)
      continue;
    const auto& now = f->ring.stats();
    const double n = static_cast<double>(f->requests);
    std::fprintf(stderr, "%s: %.3f io_uring_enter, %.3f SQEs, %.3f CQEs per request\n",
                 path_name(f->kind), static_cast<double>(now.enters - f->before.enters) / n,
                 static_cast<double>(now.sqes - f->before.sqes) / n,
                 static_cast<double>(now.cqes - f->before.cqes) / n);
  }
  if (const char* idle = std::getenv("VTR_HTTP_IDLE"); idle && idle[0] == '1') {
    report_idle(path::byte_stream);
    report_idle(path::exchange);
  }
}

[[maybe_unused]] const int at_exit = std::atexit(&report);

} // namespace

BENCHMARK("http over uring: keep-alive GET, tcp_stream", n) { run(path::byte_stream, n); }
BENCHMARK("http over uring: keep-alive GET, tcp_exchange_stream via adapter", n) {
  run(path::exchange, n);
}

VTR_BENCH_MAIN

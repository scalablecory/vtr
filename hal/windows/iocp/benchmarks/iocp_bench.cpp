// What the port costs over the Windows calls beneath it, all on loopback: a UDP datagram
// through the awaiters and through plain blocking calls, a TCP round trip, and bulk TCP. Also
// one reading of the port's clock.
#include <array>
#include <cstring>
#include <thread>

#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/iocp/doorbell.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/buffer_pool.hpp>

#define NOMINMAX
#include <winsock2.h>

using namespace vtr;

namespace {
const io::ipv4_endpoint loopback{io::ipv4_address::from_octets(127, 0, 0, 1), 0};
constexpr std::uint32_t bulk_bytes = 65536;
fixed_buffer_pool<bulk_bytes, 8> bulk_pool; // too large for the stack

void require(bool ok) {
  if (!ok)
    __builtin_trap();
}
// Runs the port until the coroutine that was started sets `done`.
void run(iocp::port& port, const bool& done) {
  while (!done)
    port.wait(time::instant::max());
}

task<void> datagrams(iocp::udp_socket& from, iocp::udp_socket& to, buffer_pool& pool,
                     std::uint64_t n, bool* done) {
  const auto at = to.local_endpoint();
  for (std::uint64_t i = 0; i < n; ++i) {
    lease out = pool.try_acquire();
    out.append(64);
    auto sent = co_await from.send_to(std::move(out), at);
    auto got = co_await to.receive_from(pool.try_acquire());
    require(sent.status && got.status && got.status->size == 64);
  }
  *done = true;
}

struct streams {
  iocp::port port;
  iocp::tcp_stream client, server;
  streams() {
    auto listener = iocp::tcp_listener::listen(port, loopback, 16, {.nodelay = true});
    bool accepted = false, connected = false;
    start_detached(accept(listener, &accepted));
    start_detached(connect(listener.local_endpoint(), &connected));
    run(port, connected);
    run(port, accepted);
  }
  task<void> accept(iocp::tcp_listener& listener, bool* done) {
    auto stream = co_await listener.accept();
    require(stream.has_value());
    server = std::move(*stream);
    *done = true;
  }
  task<void> connect(io::ipv4_endpoint to, bool* done) {
    auto stream = co_await iocp::connect(port, to, {}, {.nodelay = true});
    require(stream.has_value());
    client = std::move(*stream);
    *done = true;
  }
};

task<void> round_trips(streams& pair, buffer_pool& pool, std::uint64_t n, bool* done) {
  for (std::uint64_t i = 0; i < n; ++i) {
    lease out = pool.try_acquire();
    out.append(64);
    (void)co_await pair.client.write(std::move(out));
    auto asked = co_await pair.server.read(pool.try_acquire());
    (void)co_await pair.server.write(std::move(asked.buffer));
    auto answered = co_await pair.client.read(pool.try_acquire());
    require(answered.status && *answered.status == 64);
  }
  *done = true;
}

task<void> send_bulk(iocp::tcp_stream& to, std::uint64_t n) {
  for (std::uint64_t i = 0; i < n; ++i) {
    lease out = bulk_pool.try_acquire();
    out.append(bulk_bytes);
    require((co_await io::write_all(to, std::move(out))).status.has_value());
  }
}
task<void> read_bulk(iocp::tcp_stream& from, std::uint64_t bytes, bool* done) {
  while (bytes > 0) {
    auto got = co_await from.read(bulk_pool.try_acquire());
    require(got.status && *got.status > 0);
    bytes -= *got.status;
  }
  *done = true;
}
} // namespace

BENCHMARK("iocp: UDP 64-byte datagram over loopback, send and receive", n) {
  iocp::port port;
  fixed_buffer_pool<2048, 8> pool;
  auto from = iocp::udp_socket::bind(port, loopback);
  auto to = iocp::udp_socket::bind(port, loopback);
  bool done = false;
  start_detached(datagrams(from, to, pool, n, &done));
  run(port, done);
}

BENCHMARK("iocp: the same with blocking sendto and recvfrom, no port", n) {
  iocp::port port; // starts Winsock
  const SOCKET from = ::socket(AF_INET, SOCK_DGRAM, 0);
  const SOCKET to = ::socket(AF_INET, SOCK_DGRAM, 0);
  ::sockaddr_in at{};
  at.sin_family = AF_INET;
  at.sin_addr.s_addr = ::htonl(INADDR_LOOPBACK);
  int size = sizeof at;
  auto* address = reinterpret_cast<::sockaddr*>(&at);
  require(::bind(from, address, sizeof at) == 0 && ::bind(to, address, sizeof at) == 0 &&
          ::getsockname(to, address, &size) == 0);
  std::array<char, 2048> buffer{};
  for (std::uint64_t i = 0; i < n; ++i) {
    require(::sendto(from, buffer.data(), 64, 0, address, sizeof at) == 64);
    require(::recvfrom(to, buffer.data(), buffer.size(), 0, nullptr, nullptr) == 64);
  }
  ::closesocket(from);
  ::closesocket(to);
}

BENCHMARK("iocp: TCP 64-byte request and answer over loopback, one connection", n) {
  streams pair;
  fixed_buffer_pool<2048, 8> pool;
  bool done = false;
  start_detached(round_trips(pair, pool, n, &done));
  run(pair.port, done);
}

BENCHMARK("iocp: TCP bulk over loopback, per 64 KiB", n) {
  streams pair;
  bool done = false;
  start_detached(send_bulk(pair.client, n));
  start_detached(read_bulk(pair.server, n * bulk_bytes, &done));
  run(pair.port, done);
}

namespace {
task<void> answer(iocp::doorbell& mine, iocp::doorbell& other, std::uint64_t n, bool starts,
                  bool* done) {
  if (starts)
    other.ring();
  for (std::uint64_t i = 0; i < n; ++i) {
    co_await mine.wait();
    if (!starts || i + 1 < n)
      other.ring();
  }
  *done = true;
}
} // namespace

BENCHMARK("iocp: one reading of the clock", n) {
  const iocp::monotonic_clock clock;
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(clock.now());
}

BENCHMARK("iocp: a doorbell rung and waited for, on one thread", n) {
  iocp::port port;
  iocp::doorbell bell = iocp::doorbell::open(port);
  bool done = false;
  start_detached(answer(bell, bell, n, true, &done));
  run(port, done);
}

BENCHMARK("iocp: two sleeping threads wake each other by doorbell, one round", n) {
  iocp::port ports[2];
  iocp::doorbell bells[2] = {iocp::doorbell::open(ports[0]), iocp::doorbell::open(ports[1])};
  const auto side = [&](int me) {
    bool done = false;
    start_detached(answer(bells[me], bells[1 - me], n, me == 0, &done));
    run(ports[me], done);
  };
  std::thread other(side, 1);
  side(0);
  other.join();
}

VTR_BENCH_MAIN

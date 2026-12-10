// io_uring backend costs: a NOP through the ring (slot, SQE, io_uring_enter, CQE, slot
// completion) alone and 32 per enter, and a UDP datagram over loopback through the
// datagram socket (send_to and receive_from awaiters, both completions).
#include <array>
#include <cstring>
#include <span>

#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/gather.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/uring/net.hpp>

using namespace vtr;

namespace {
const io::ipv4_address loopback = io::ipv4_address::from_octets(127, 0, 0, 1);

// One NOP whose slot is abandoned up front, so its completion releases it.
bool queue_nop(uring::ring& r) {
  auto* s = r.table().allocate();
  auto* e = r.sqe();
  if (!s || !e)
    return false;
  e->opcode = IORING_OP_NOP;
  e->user_data = r.table().id_of(*s).pack();
  r.table().abandon(*s);
  return true;
}

void nops(std::uint64_t n, unsigned batch) {
  uring::sized_ring<> r;
  if (!r.init(256))
    __builtin_trap();
  for (std::uint64_t i = 0; i < n; i += batch) {
    for (unsigned k = 0; k < batch; ++k)
      if (!queue_nop(r))
        __builtin_trap();
    while (r.table().in_use() > 0)
      r.wait(time::instant::max());
  }
}

task<void> ping_pong(uring::udp_socket& a, uring::udp_socket& b, io::ipv4_endpoint to_b,
                     buffer_pool& pool, std::uint64_t n, bool& ok, bool& done) {
  for (std::uint64_t i = 0; i < n; ++i) {
    lease out = pool.try_acquire();
    out.append(64);
    auto sent = co_await a.send_to(std::move(out), to_b);
    auto got = co_await b.receive_from(pool.try_acquire());
    if (!sent.status || !got.status || got.status->size != 64) {
      done = true;
      co_return;
    }
  }
  ok = done = true;
}
} // namespace

BENCHMARK("uring: NOP submit and complete, one per enter", n) { nops(n, 1); }
BENCHMARK("uring: NOP submit and complete, 32 per enter (per 32 NOPs)", n) { nops(n * 32, 32); }

BENCHMARK("uring: UDP 64-byte datagram over loopback, send and receive", n) {
  uring::sized_ring<> r;
  if (!r.init(256))
    __builtin_trap();
  fixed_buffer_pool<2048, 8> pool;
  auto a = uring::udp_socket::bind(r, {loopback, 0});
  auto b = uring::udp_socket::bind(r, {loopback, 0});
  if (!a || !b)
    __builtin_trap();
  bool ok = false, done = false;
  start_detached(ping_pong(*a, *b, b->local_endpoint(), pool, n, ok, done));
  for (;;) { // `done` is set by the coroutine, which the ring's completions resume
    if (done)
      break;
    r.wait(time::instant::max());
  }
  if (!ok)
    __builtin_trap();
}

namespace {
// The sender writes 64 KiB owned leases; the receiver reads them all. Zero-copy or not.
task<void> pump_owned(uring::tcp_stream& tx, uring::tcp_stream& rx, buffer_pool& txp,
                      buffer_pool& rxp, std::uint64_t n, bool& done) {
  std::uint64_t got = 0;
  const std::uint64_t want = n * 65536;
  std::uint64_t sent = 0;
  while (got < want) {
    if (sent < n) {
      lease l = txp.try_acquire();
      if (!l.empty()) {
        l.append(65536);
        (void)co_await tx.write_owned(std::move(l));
        ++sent;
      }
    }
    auto c = co_await rx.read(rxp.try_acquire());
    if (!c.status || *c.status == 0)
      break;
    got += *c.status;
  }
  done = true;
}
task<void> accept_one(uring::tcp_listener& l, uring::tcp_stream* out) {
  auto s = co_await l.accept();
  if (s)
    *out = std::move(*s);
}
task<void> connect_one(uring::ring& r, io::ipv4_endpoint to, uring::tcp_stream* out) {
  auto s = co_await uring::connect(r, to);
  if (s)
    *out = std::move(*s);
}
// An HTTP chunk around a borrowed 16 KiB body: the size line, the body and its CRLF as
// three writes, or as one gather write (one sendmsg); the peer reads each chunk whole.
task<void> pump_chunks(uring::tcp_stream& tx, uring::tcp_stream& rx, buffer_pool& txp,
                       buffer_pool& rxp, std::span<std::byte> body, std::uint64_t n, bool gather,
                       bool& done) {
  static constexpr char head[] = "4000\r\n";
  static constexpr char crlf[] = "\r\n";
  const auto head_b = std::as_bytes(std::span(head, 6));
  const auto crlf_b = std::as_bytes(std::span(crlf, 2));
  const std::uint64_t per = 6 + body.size() + 2;
  for (std::uint64_t i = 0; i < n; ++i) {
    if (gather) {
      lease g = txp.try_acquire();
      if (!io::gather::begin(g) || !io::gather::add_copy(g, head_b) ||
          !io::gather::add_borrowed(g, body) || !io::gather::add_copy(g, crlf_b))
        __builtin_trap();
      if (!(co_await io::write_all_gather(tx, std::move(g))).status)
        break;
    } else {
      lease h = txp.try_acquire();
      std::memcpy(h.append(6).data(), head, 6);
      if (!(co_await io::write_all(tx, std::move(h))).status)
        break;
      lease b = lease::borrow(body);
      b.commit(static_cast<std::uint32_t>(body.size()));
      if (!(co_await io::write_all(tx, std::move(b))).status)
        break;
      lease c = txp.try_acquire();
      std::memcpy(c.append(2).data(), crlf, 2);
      if (!(co_await io::write_all(tx, std::move(c))).status)
        break;
    }
    std::uint64_t got = 0;
    while (got < per) {
      auto c = co_await rx.read(rxp.try_acquire());
      if (!c.status || *c.status == 0) {
        done = true;
        co_return;
      }
      got += *c.status;
    }
  }
  done = true;
}
void chunk_sends(std::uint64_t n, bool gather) {
  uring::sized_ring<> r;
  if (!r.init(256))
    __builtin_trap();
  fixed_buffer_pool<1024, 8> txp;
  fixed_buffer_pool<65536, 4> rxp;
  static std::array<std::byte, 16384> body{};
  auto l = uring::tcp_listener::listen(r, {loopback, 0}, 128, {.nodelay = true});
  if (!l)
    __builtin_trap();
  uring::tcp_stream a, b;
  start_detached(accept_one(*l, &b));
  start_detached(connect_one(r, l->local_endpoint(), &a));
  while (a.fd() < 0 || b.fd() < 0)
    r.wait(time::instant::max());
  bool done = false;
  // The accepted end writes: it inherits the listener's nodelay, so Nagle's algorithm
  // does not hold the three-write variant's small trailing write.
  start_detached(pump_chunks(b, a, txp, rxp, body, n, gather, done));
  for (;;) { // `done` is set by the coroutine, which the ring's completions resume
    if (done)
      break;
    r.wait(time::instant::max());
  }
}
void owned_sends(std::uint64_t n, bool zero_copy) {
  uring::sized_ring<> r;
  if (!r.init(256))
    __builtin_trap();
  fixed_buffer_pool<65536, 8> txp, rxp;
  auto l = uring::tcp_listener::listen(r, {loopback, 0});
  if (!l)
    __builtin_trap();
  uring::tcp_stream a, b;
  start_detached(accept_one(*l, &b));
  start_detached(connect_one(r, l->local_endpoint(), &a));
  while (a.fd() < 0 || b.fd() < 0)
    r.wait(time::instant::max());
  a.set_zero_copy(zero_copy);
  bool done = false;
  start_detached(pump_owned(a, b, txp, rxp, n, done));
  for (;;) { // `done` is set by the coroutine, which the ring's completions resume
    if (done)
      break;
    r.wait(time::instant::max());
  }
}
} // namespace

// Zero copy pays for large sends, if at all, and costs a second completion per send: the
// numbers decide whether a composition turns it on (timings on a quiet machine: phase 8's
// carried list).
BENCHMARK("uring: 64 KiB owned send over loopback TCP, ordinary", n) { owned_sends(n, false); }
BENCHMARK("uring: 64 KiB owned send over loopback TCP, zero copy", n) { owned_sends(n, true); }
// Phase 8: whether the gather write pays for http's chunked write_borrowed.
BENCHMARK("uring: 16 KiB borrowed HTTP chunk over loopback TCP, three writes", n) {
  chunk_sends(n, false);
}
BENCHMARK("uring: 16 KiB borrowed HTTP chunk over loopback TCP, one gather write", n) {
  chunk_sends(n, true);
}

VTR_BENCH_MAIN

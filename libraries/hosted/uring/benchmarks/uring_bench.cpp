// io_uring backend costs: a NOP through the ring (slot, SQE, io_uring_enter, CQE, slot
// completion) alone and 32 per enter, and a UDP datagram over loopback through the
// datagram socket (send_to and receive_from awaiters, both completions).
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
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

VTR_BENCH_MAIN

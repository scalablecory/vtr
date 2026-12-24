// What a pass of the event loop costs over Windows' completion port when nothing is ready:
// an executor with one timer far away, and a read waiting on a socket. The pass is the
// loop's own (exec::event_loop), its sleep replaced by a wait whose deadline has passed, so
// that the pass is measured and not the sleep.
#include <vtr/bench/bench.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/iocp/net.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace vtr;

namespace {
const io::ipv4_endpoint loopback{io::ipv4_address::from_octets(127, 0, 0, 1), 0};

struct sleepless {
  iocp::port& port;
  bool poll() noexcept { return port.poll(); }
  void wait(time::instant) noexcept { port.wait(time::instant{}); }
};

task<void> sleeper(exec::executor& ex, io::cancel_token stop) {
  (void)co_await ex.sleep_for(time::seconds(3600), stop);
}
task<void> reader(iocp::udp_socket& from, lease buffer, io::cancel_token stop) {
  (void)co_await from.receive_from(std::move(buffer), stop);
}
} // namespace

BENCHMARK("windows: an idle pass of the event loop, one timer and one read waiting", n) {
  iocp::port port;
  iocp::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  fixed_buffer_pool<2048, 1> pool;
  auto socket = iocp::udp_socket::bind(port, loopback);
  io::cancel_source stop;
  ex.spawn(sleeper(ex, stop.token()));
  ex.spawn(reader(socket, pool.try_acquire(), stop.token()));
  sleepless loop{port};
  std::uint64_t passes = 0;
  // Asked twice a pass: before it, and before it sleeps.
  exec::event_loop(ex, [&] { return ++passes > 2 * n; }, loop);
  stop.request_cancel();
  exec::drain(ex, port);
}

VTR_BENCH_MAIN

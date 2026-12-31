// http's suite of rooms (vtr/http/testing/rooms.hpp) over HTTP/2 on io_uring's sockets, on the
// loopback address.
#include "rooms_over.hpp"
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/net.hpp>

using namespace vtr;

namespace {

struct loopback {
  loopback() { VTR_ASSERT(ring.init().has_value()); }
  uring::ring ring;
  uring::monotonic_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  exec::executor& timers() { return ex; }
  void spawn(task<void> work) { ex.spawn(std::move(work)); }
  static task<void> accept(uring::tcp_listener& at, uring::tcp_stream* out) {
    auto got = co_await at.accept();
    VTR_ASSERT(got.has_value());
    *out = std::move(*got);
  }
  static task<void> dial(uring::ring& on, io::ipv4_endpoint to, uring::tcp_stream* out) {
    auto got = co_await uring::connect(on, to);
    VTR_ASSERT(got.has_value());
    *out = std::move(*got);
  }
  using stream = io::legacy_stream<uring::tcp_stream>;
  task<std::pair<stream, stream>> connect() {
    auto listener =
        uring::tcp_listener::listen(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
    uring::tcp_stream near, far;
    co_await when_all(accept(listener, &far), dial(ring, listener.local_endpoint(), &near));
    co_return std::pair<stream, stream>(std::move(near), std::move(far));
  }
};

} // namespace

TEST_CASE("rooms: the shared suite passes over HTTP/2 on io_uring's sockets") {
  loopback net;
  http2_rooms::over all(net);
  io::testing::report results;
  exec::run(net.ex, all.run(&results), net.ring);
  CHECK(http2_rooms::passed(results));
}

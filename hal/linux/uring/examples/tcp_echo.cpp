// TCP echo server on io_uring, with no executor: each connection is a detached task and
// the ring itself is the event loop. Usage: tcp_echo [port]  (prints the port it bound)
#include <cstdio>
#include <cstdlib>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/uring/net.hpp>

namespace {
vtr::fixed_buffer_pool<4096, 256> pool;

// A connection ends at end of stream, when the pool is empty, or when the peer resets it
// (the stream throws connection_failure: decision 0096).
vtr::task<void> echo(vtr::uring::tcp_stream s) {
  try {
    for (;;) {
      auto l = pool.try_acquire();
      if (l.empty())
        break;
      auto r = co_await s.read(std::move(l));
      if (!r.status || *r.status == 0)
        break;
      auto w = co_await vtr::io::write_all(s, std::move(r.buffer));
      if (!w.status)
        break;
    }
  } catch (const vtr::connection_failure&) {
  }
}

// accept's failures are values (connection_aborted, closed); anything else would throw
// and end the program, which is what an echo server out of descriptors should do.
vtr::task<void> serve(vtr::uring::tcp_listener& listener) {
  for (;;) {
    auto s = co_await listener.accept();
    if (!s)
      continue;
    vtr::start_detached(echo(std::move(*s)));
  }
}
} // namespace

int main(int argc, char** argv) {
  vtr::uring::ring ring;
  if (!ring.init()) {
    std::fprintf(stderr, "io_uring setup failed\n");
    return 1;
  }
  auto port = static_cast<std::uint16_t>(argc > 1 ? std::atoi(argv[1]) : 0);
  vtr::uring::tcp_listener listener;
  try {
    listener = vtr::uring::tcp_listener::listen(
        ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
  } catch (const vtr::failure& f) {
    std::fprintf(stderr, "listen failed: %s\n", vtr::io::to_string(f.code()).data());
    return 1;
  }
  std::printf("listening on %u\n", listener.local_endpoint().port());
  std::fflush(stdout);
  if (!vtr::start_detached(serve(listener))) {
    std::fprintf(stderr, "no memory to start\n");
    return 1;
  }
  for (;;)
    ring.wait(vtr::time::instant::max());
}

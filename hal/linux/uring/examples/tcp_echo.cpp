// TCP echo server on io_uring, with no executor: each connection is a detached task and
// the ring itself is the event loop. Usage: tcp_echo [port]  (prints the port it bound)
#include <cstdio>
#include <cstdlib>
#include <vtr/coro/detached.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/uring/net.hpp>

namespace {
vtr::fixed_buffer_pool<4096, 256> pool;

vtr::task<void> echo(vtr::uring::tcp_stream s) {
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
}

vtr::task<void> serve(vtr::uring::tcp_listener& l) {
  for (;;) {
    auto s = co_await l.accept();
    if (!s)
      continue;
    vtr::start_detached(echo(std::move(*s)));
  }
}
} // namespace

int main(int argc, char** argv) {
  vtr::uring::sized_ring<> ring;
  if (!ring.init()) {
    std::fprintf(stderr, "io_uring setup failed\n");
    return 1;
  }
  auto port = static_cast<std::uint16_t>(argc > 1 ? std::atoi(argv[1]) : 0);
  auto l = vtr::uring::tcp_listener::listen(
      ring, {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
  if (!l) {
    std::fprintf(stderr, "listen failed: %s\n", vtr::io::to_string(l.error()).data());
    return 1;
  }
  std::printf("listening on %u\n", l->local_endpoint().port());
  std::fflush(stdout);
  vtr::start_detached(serve(*l));
  for (;;)
    ring.wait(vtr::time::instant::max());
}

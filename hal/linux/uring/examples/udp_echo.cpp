// UDP echo server on io_uring, with no executor. Usage: udp_echo [port]
#include <cstdio>
#include <cstdlib>
#include <vtr/coro/detached.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/uring/net.hpp>

namespace {
vtr::fixed_buffer_pool<2048, 16> pool;

// Echoes until a receive or send throws (the socket closed, or the kernel failed it). A
// value (an ICMP-derived code for an earlier reply) skips that datagram; with one receive
// in flight on a 64-entry ring there is always an SQE, so no_buffer_space does not recur.
vtr::task<void> serve(vtr::uring::udp_socket& s) {
  try {
    for (;;) {
      auto r = co_await s.receive_from(pool.try_acquire());
      if (!r.status)
        continue;
      (void)co_await s.send_to(std::move(r.buffer), r.status->source);
    }
  } catch (const vtr::failure& f) {
    std::fprintf(stderr, "udp_echo: %s\n", f.what());
  }
}
} // namespace

int main(int argc, char** argv) {
  vtr::uring::sized_ring<64> ring; // one receive and a few sends in flight
  if (!ring.init())
    return 1;
  auto port = static_cast<std::uint16_t>(argc > 1 ? std::atoi(argv[1]) : 0);
  try {
    auto s = vtr::uring::udp_socket::bind(ring,
                                          {vtr::io::ipv4_address::from_octets(127, 0, 0, 1), port});
    std::printf("listening on %u\n", s.local_endpoint().port());
    std::fflush(stdout);
    vtr::start_detached(serve(s));
    for (;;)
      ring.wait(vtr::time::instant::max());
  } catch (const vtr::failure& f) {
    std::fprintf(stderr, "udp_echo: %s\n", f.what());
    return 1;
  }
}

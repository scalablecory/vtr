// linklocal: the engine's cost per claim (start, every step to the bind, stop) and the ARP
// rewrite's per frame, which runs on every frame a link-local host sends.
#include <array>
#include <cstddef>
#include <vtr/bench/bench.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/linklocal/engine.hpp>

using namespace vtr;

BENCHMARK("linklocal: a whole claim (start, probes, bind, stop)", n) {
  linklocal::engine e({.seed = random::key{1, 2}, .mac = io::mac_address{{2, 0, 0, 0, 0, 1}}});
  time::instant now{};
  for (std::uint64_t i = 0; i < n; ++i) {
    e.start(now);
    while (e.current() != linklocal::state::bound) {
      const linklocal::action a = e.step(now, false);
      now = a.next;
    }
    bench::do_not_optimize(e.stop());
  }
}

BENCHMARK("linklocal: the ARP rewrite on a frame that is not ARP", n) {
  std::array<std::byte, 64> frame{};
  frame[12] = std::byte{0x08}; // IPv4
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(frame);
    linklocal::broadcast_link_local_arp(frame);
  }
}

VTR_BENCH_MAIN

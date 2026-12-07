#include <vtr/bench/bench.hpp>
#include <vtr/udp/udp.hpp>

using namespace vtr;

namespace {
const auto src = io::ipv4_address::from_octets(10, 0, 0, 1);
const auto dst = io::ipv4_address::from_octets(10, 0, 0, 2);
} // namespace

BENCHMARK("udp: finish 512 B datagram", n) {
  static std::byte seg[udp::header_size + 512]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    udp::finish(seg, 5353, 5353, src, dst);
    bench::do_not_optimize(seg);
  }
}

BENCHMARK("udp: parse and verify 512 B datagram", n) {
  static std::byte seg[udp::header_size + 512]{};
  udp::finish(seg, 5353, 5353, src, dst);
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(seg);
    auto p = udp::parse(seg, src, dst, true);
    bench::do_not_optimize(p);
  }
}

VTR_BENCH_MAIN

#include <vtr/bench/bench.hpp>
#include <vtr/ip/ipv4.hpp>

using namespace vtr;

BENCHMARK("ip: write header", n) {
  std::byte p[ip::header_size];
  ip::header h;
  h.total_length = 1500;
  h.protocol = ip::proto::tcp;
  h.source = io::ipv4_address::from_octets(10, 0, 0, 1);
  h.destination = io::ipv4_address::from_octets(10, 0, 0, 2);
  for (std::uint64_t i = 0; i < n; ++i) {
    h.id = static_cast<std::uint16_t>(i);
    ip::write(p, h);
    bench::do_not_optimize(p);
  }
}

BENCHMARK("ip: parse with checksum, 1500 B", n) {
  static std::byte p[1500]{};
  ip::header h;
  h.total_length = sizeof p;
  h.protocol = ip::proto::tcp;
  ip::write(p, h);
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(p);
    auto r = ip::parse(p, true);
    bench::do_not_optimize(r);
  }
}

BENCHMARK("ip: checksum over 1460 B", n) {
  static std::byte d[1460]{};
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(d);
    auto c = ip::checksum(d);
    bench::do_not_optimize(c);
  }
}

namespace {
template <class F>
void sum_loop(std::uint64_t n, std::span<const std::byte> d, F f) {
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(d);
    auto c = ip::checksum_fold(f(0, d));
    bench::do_not_optimize(c);
  }
}
std::byte data[65536];
} // namespace

// Each implementation over an IPv4 header, a full TCP segment and a 64 KiB buffer.
// (BENCHMARK names itself by line: one per line.)
BENCHMARK("ip: checksum bytewise, 20 B", n) {
  sum_loop(n, std::span(data, 20), ip::detail::checksum_add_bytewise);
}
BENCHMARK("ip: checksum bytewise, 1460 B", n) {
  sum_loop(n, std::span(data, 1460), ip::detail::checksum_add_bytewise);
}
BENCHMARK("ip: checksum bytewise, 64 KiB", n) {
  sum_loop(n, std::span(data), ip::detail::checksum_add_bytewise);
}
BENCHMARK("ip: checksum wide, 20 B", n) {
  sum_loop(n, std::span(data, 20), ip::detail::checksum_add_wide);
}
BENCHMARK("ip: checksum wide, 1460 B", n) {
  sum_loop(n, std::span(data, 1460), ip::detail::checksum_add_wide);
}
BENCHMARK("ip: checksum wide, 64 KiB", n) {
  sum_loop(n, std::span(data), ip::detail::checksum_add_wide);
}
#if VTR_IP_HAVE_SSE2
BENCHMARK("ip: checksum sse2, 20 B", n) {
  sum_loop(n, std::span(data, 20), ip::detail::checksum_add_sse2);
}
BENCHMARK("ip: checksum sse2, 1460 B", n) {
  sum_loop(n, std::span(data, 1460), ip::detail::checksum_add_sse2);
}
BENCHMARK("ip: checksum sse2, 64 KiB", n) {
  sum_loop(n, std::span(data), ip::detail::checksum_add_sse2);
}
#endif
#if VTR_IP_HAVE_NEON
BENCHMARK("ip: checksum neon, 20 B", n) {
  sum_loop(n, std::span(data, 20), ip::detail::checksum_add_neon);
}
BENCHMARK("ip: checksum neon, 1460 B", n) {
  sum_loop(n, std::span(data, 1460), ip::detail::checksum_add_neon);
}
BENCHMARK("ip: checksum neon, 64 KiB", n) {
  sum_loop(n, std::span(data), ip::detail::checksum_add_neon);
}
#endif

VTR_BENCH_MAIN

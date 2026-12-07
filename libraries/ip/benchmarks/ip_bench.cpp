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

VTR_BENCH_MAIN

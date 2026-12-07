#include <vtr/bench/bench.hpp>
#include <vtr/ethernet/ethernet.hpp>

using namespace vtr;

BENCHMARK("ethernet: parse header and ARP", n) {
  std::byte f[ethernet::header_size + ethernet::arp_size]{};
  const io::mac_address me{{2, 0, 0, 0, 0, 1}};
  ethernet::write(f, {io::mac_address::broadcast(), me, ethernet::type_arp});
  ethernet::write_arp(std::span(f).subspan(ethernet::header_size),
                      {ethernet::arp_op::request,
                       me,
                       io::ipv4_address::from_octets(10, 0, 0, 1),
                       {},
                       io::ipv4_address::from_octets(10, 0, 0, 2)});
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(f);
    auto h = ethernet::parse(f);
    auto a = ethernet::parse_arp(std::span(f).subspan(ethernet::header_size));
    bench::do_not_optimize(h);
    bench::do_not_optimize(a);
  }
}

BENCHMARK("ethernet: neighbor lookup, 16 entries", n) {
  ethernet::neighbor_cache<16> c;
  const time::instant now{0};
  for (std::uint8_t k = 0; k < 16; ++k)
    c.learn(io::ipv4_address::from_octets(10, 0, 0, k + 1), io::mac_address{{2, 0, 0, 0, 0, k}},
            now, true);
  for (std::uint64_t i = 0; i < n; ++i) {
    auto m = c.lookup(
        io::ipv4_address::from_octets(10, 0, 0, static_cast<std::uint8_t>(1 + i % 16)), now);
    bench::do_not_optimize(m);
  }
}

VTR_BENCH_MAIN

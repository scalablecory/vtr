#include <vtr/bench/bench.hpp>
#include <vtr/dhcp/dhcp.hpp>

using namespace vtr;

BENCHMARK("dhcp: build REQUEST", n) {
  dhcp::request_fields f;
  f.type = dhcp::message_type::request;
  f.mac = io::mac_address{{2, 0, 0, 0, 0, 1}};
  f.requested = io::ipv4_address::from_octets(192, 168, 1, 50);
  f.server_id = io::ipv4_address::from_octets(192, 168, 1, 1);
  f.hostname = "vtr";
  std::byte buf[576];
  for (std::uint64_t i = 0; i < n; ++i) {
    f.xid = static_cast<std::uint32_t>(i);
    auto len = dhcp::build(buf, f);
    bench::do_not_optimize(len);
    bench::do_not_optimize(buf);
  }
}

BENCHMARK("dhcp: parse message", n) {
  dhcp::request_fields f;
  f.type = dhcp::message_type::request;
  f.mac = io::mac_address{{2, 0, 0, 0, 0, 1}};
  f.requested = io::ipv4_address::from_octets(192, 168, 1, 50);
  f.server_id = io::ipv4_address::from_octets(192, 168, 1, 1);
  f.hostname = "vtr";
  std::byte buf[576];
  const auto len = dhcp::build(buf, f);
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(buf);
    auto m = dhcp::parse(std::span(buf, len));
    bench::do_not_optimize(m);
  }
}

VTR_BENCH_MAIN

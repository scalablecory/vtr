#include <vtr/bench/bench.hpp>
#include <vtr/dhcp6/dhcp6.hpp>

using namespace vtr;

namespace {
const dhcp6::duid me = dhcp6::duid::from_mac(io::mac_address{{2, 0, 0, 0, 0, 1}});
const dhcp6::duid server = dhcp6::duid::from_mac(io::mac_address{{2, 0, 0, 0, 0, 2}});

dhcp6::request_fields request() {
  dhcp6::request_fields f;
  f.type = dhcp6::message_type::request;
  f.client = &me;
  f.server = &server;
  f.ia = true;
  f.iaid = 1;
  f.address = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x50);
  return f;
}
} // namespace

BENCHMARK("dhcp6: build Request", n) {
  auto f = request();
  std::byte buf[dhcp6::max_request_size];
  for (std::uint64_t i = 0; i < n; ++i) {
    f.xid = static_cast<std::uint32_t>(i) & 0xffffff;
    auto len = dhcp6::build(buf, f);
    bench::do_not_optimize(len);
    bench::do_not_optimize(buf);
  }
}

BENCHMARK("dhcp6: parse Reply", n) {
  // A Reply looks like the Request with the server's lifetimes; the Request's own bytes
  // with its type changed parse the same options.
  auto f = request();
  std::byte buf[dhcp6::max_request_size];
  const auto len = dhcp6::build(buf, f);
  buf[0] = std::byte{7};
  for (std::uint64_t i = 0; i < n; ++i) {
    bench::do_not_optimize(buf);
    auto m = dhcp6::parse(std::span(buf, len), 1);
    bench::do_not_optimize(m);
  }
}

VTR_BENCH_MAIN

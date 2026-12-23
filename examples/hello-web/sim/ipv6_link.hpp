// The IPv6 side of hello-web's dual-stack and IPv6-only twins (twin_ipv6.cpp), what the
// netns lab's dnsmasq does with `--enable-ra` and `--dhcp-range=::,constructor:...,ra-stateless`:
// a router port that advertises the twin's prefix (ntp_servers.hpp's prefix6) for SLAAC
// with the Other flag (RFC 4861 4.2, 4.6.2), and a stateless DHCPv6 server (RFC 8415 18.3.6)
// on a simulated host that answers each Information-request with its DNS server.
//
// The advertisement and the Reply are built by hand, as dhcp6_test.cpp's router and server
// build theirs (libraries/net/dhcp6/tests/dhcp6_test.cpp: mirrored there; change both).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/core/endian.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web_host/ipv6_option.hpp>

#include "ntp_servers.hpp"
#ifdef HELLO_TWIN_HYPERV
#include "hyperv_link.hpp"
#endif

namespace hello_twin {

namespace v6 = vtr::ip::v6;
namespace icmp6 = vtr::ip::icmp6;

// Every host of hello_web_twin's segments has IPv6: hello.cpp asks for web::ipv6, whose part
// needs the application's stack to have it (the address table web::ipv6's needs size).
inline constexpr net::stack_limits twin_limits = [] {
  net::stack_limits limits;
  limits.ipv6_addresses = web::ipv6::addresses;
  return limits;
}();
#ifdef HELLO_TWIN_HYPERV // hello_web_twin_hyperv: the application's host is on NetVSC
using twin_network =
    hyperv_network<net::testing::limited_sim_network<net::testing::with_ipv6, twin_limits>>;
// NetVSC looks for a silent host every quarter of its keepalive_idle, 1.25 s.
inline constexpr unsigned adapter_timers_in_30_s = 24;
#else
using twin_network = net::testing::limited_sim_network<net::testing::with_ipv6, twin_limits>;
inline constexpr unsigned adapter_timers_in_30_s = 0;
#endif

// The router's port: MAC 02:00:00:00:00:fe, link-local fe80::fe.
inline constexpr io::mac_address router_mac{{0x02, 0, 0, 0, 0, 0xfe}};
inline constexpr io::ipv6_address router_ll =
    io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0xfe);

// Advertises prefix6/64 (on-link, autonomous) with the Other flag, as no default router
// (router lifetime 0: everything the twin reaches is on the link), to all nodes, every
// `period` until `stop`.
class ipv6_router {
public:
  static constexpr time::duration period = time::seconds(4); // RFC 4861 6.2.1's floor is 3 s
  explicit ipv6_router(sim::ethernet_segment& seg) : port_(seg, router_mac) {}

  vtr::task<void> run(exec::executor& ex, io::cancel_token stop) {
    while (!stop.requested()) {
      advertise();
      co_await io::pause_until(ex, ex.now() + period, stop);
    }
  }
  [[nodiscard]] unsigned sent() const noexcept { return sent_; }

private:
  void advertise() {
    std::array<std::byte, 16 + 8 + 32> msg{};
    msg[0] = std::byte{icmp6::type::router_advertisement};
    msg[5] = std::byte{0x40}; // O: other configuration (DNS) from DHCPv6
    std::size_t at = 16;
    at += icmp6::nd::write_link_layer_option(msg.data() + at, icmp6::nd::option::source_link_layer,
                                             router_mac);
    std::byte* prefix = msg.data() + at;
    prefix[0] = std::byte{icmp6::nd::option::prefix_information};
    prefix[1] = std::byte{4};
    prefix[2] = std::byte{64};
    prefix[3] = std::byte{0xc0};   // L and A
    store_be32(prefix + 4, 86400); // valid lifetime, s
    store_be32(prefix + 8, 14400); // preferred lifetime, s
    v6::write_address(prefix + 16, prefix6);
    const auto dst = io::ipv6_address::all_nodes();
    icmp6::seal(router_ll, dst, msg);
    vtr::lease frame = pool_.try_acquire();
    VTR_ASSERT(!frame.empty());
    auto out = frame.append(ethernet::header_size + v6::header_size + msg.size());
    ethernet::write(out,
                    {io::mac_address::for_ipv6_multicast(dst), router_mac, ethernet::type_ipv6});
    v6::header h;
    h.payload_length = static_cast<std::uint16_t>(msg.size());
    h.next_header = v6::next::icmp6;
    h.hop_limit = 255;
    h.source = router_ll;
    h.destination = dst;
    v6::write(out.subspan(ethernet::header_size), h);
    std::memcpy(out.data() + ethernet::header_size + v6::header_size, msg.data(), msg.size());
    (void)port_.try_transmit(std::move(frame));
    ++sent_;
  }

  sim::packet_port port_;
  fixed_buffer_pool<2048, 4> pool_;
  unsigned sent_ = 0;
};

// What the stateless DHCPv6 server saw and did.
struct dhcp6_server_stats {
  unsigned information_requests = 0;
  unsigned replies = 0;
};

// Answers each Information-request on `st` (port 547, joined to ff02::1:2) with a Reply
// naming `dns` as the DNS server (RFC 8415 18.3.6, 21.1, option 23), until `stop`. Other
// messages are ignored (no addresses are leased).
inline vtr::task<void> dhcp6_server(net::stack& st, io::ipv6_address dns, dhcp6_server_stats& stats,
                                    io::cancel_token stop) {
  auto sock = st.udp6_bind(dhcp6::server_port);
  VTR_ASSERT(st.join_group6(dhcp6::all_servers));
  const auto me = dhcp6::duid::from_mac(st.mac());
  fixed_buffer_pool<2048, 4> pool;
  while (!stop.requested()) {
    auto got = co_await sock.receive_from(pool.try_acquire(), stop);
    if (!got.status)
      break;
    const auto in = got.buffer.bytes();
    if (in.size() < 4 || std::to_integer<std::uint8_t>(in[0]) !=
                             static_cast<std::uint8_t>(dhcp6::message_type::information_request))
      continue;
    ++stats.information_requests;
    std::span<const std::byte> client_id;
    for (std::size_t at = 4; at + 4 <= in.size();) {
      const std::uint16_t code = load_be16(in.data() + at);
      const std::uint16_t length = load_be16(in.data() + at + 2);
      if (at + 4 + length > in.size())
        break;
      if (code == dhcp6::option::client_id)
        client_id = in.subspan(at + 4, length);
      at += 4 + length;
    }
    vtr::lease out = pool.try_acquire();
    if (out.empty())
      continue;
    const auto option = [&](std::uint16_t code, std::span<const std::byte> value) {
      auto at = out.append(static_cast<std::uint32_t>(4 + value.size()));
      store_be16(at.data(), code);
      store_be16(at.data() + 2, static_cast<std::uint16_t>(value.size()));
      if (!value.empty())
        std::memcpy(at.data() + 4, value.data(), value.size());
    };
    auto head = out.append(4);
    head[0] = std::byte{static_cast<std::uint8_t>(dhcp6::message_type::reply)};
    std::memcpy(head.data() + 1, in.data() + 1, 3); // the transaction ID
    option(dhcp6::option::client_id, client_id);
    option(dhcp6::option::server_id, me.view());
    option(dhcp6::option::dns_servers, std::as_bytes(std::span(dns.bytes)));
    const auto to = got.status->source;
    got.buffer = {};
    if ((co_await sock.send_to(std::move(out), to)).status)
      ++stats.replies;
  }
  sock.close();
}

} // namespace hello_twin

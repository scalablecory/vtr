// dhcp_test: the client on a host that takes an IPv4 link-local address while no lease is
// held (a dhcp::broadcast_host, decision 0112), against a server that is slow to offer (as
// dnsmasq is while it pings the address it will offer) and whose host drops a datagram from
// a source it has no route to (as Linux's reverse-path filter does): every message with
// ciaddr 0 leaves from 0.0.0.0 (RFC 2131 4.1), not from the link-local address bound in the
// meantime, so the lease comes; a renewal leaves from the leased address. On a host that is
// not a broadcast_host the same holds: INIT-REBOOT's REQUEST after the link returns leaves
// from 0.0.0.0, though the interface holds the lease it confirms.
#include <vtr/net/testing/sim_network.hpp>

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <vector>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;

namespace {
const io::ipv4_address link_local = io::ipv4_address::from_octets(169, 254, 7, 9);
constexpr std::uint8_t leased_host = 50;
constexpr duration offer_delay = seconds(2); // dnsmasq's ping of the address, shortened

// What the server saw: each message's type and IP source, and what its host dropped.
struct slow_server {
  struct seen_message {
    dhcp::message_type type;
    io::ipv4_address source;
  };
  std::vector<seen_message> seen;
  unsigned dropped = 0; // from a source neither 0.0.0.0 nor on 10.0.0.0/24
  io::cancel_source stop;
  [[nodiscard]] std::vector<io::ipv4_address> sources(dhcp::message_type type) const {
    std::vector<io::ipv4_address> out;
    for (const auto& s : seen)
      if (s.type == type)
        out.push_back(s.source);
    return out;
  }
};

std::uint32_t write_reply(std::span<std::byte> out, const dhcp::message& to,
                          dhcp::message_type type) {
  std::ranges::fill(out.first(300), std::byte{});
  out[0] = std::byte{2};
  out[1] = std::byte{1};
  out[2] = std::byte{6};
  store_be32(out.data() + 4, to.xid);
  store_be16(out.data() + 10, to.flags);
  store_be32(out.data() + 16, addr(leased_host).value);
  std::memcpy(out.data() + 28, to.chaddr.bytes.data(), to.chaddr.bytes.size());
  store_be32(out.data() + 236, dhcp::magic_cookie);
  // The type, the server, a lease of 120 s, the mask.
  const std::uint8_t options[] = {53,  1,   static_cast<std::uint8_t>(type),
                                  54,  4,   10,
                                  0,   0,   1,
                                  51,  4,   0,
                                  0,   0,   120,
                                  1,   4,   255,
                                  255, 255, 0,
                                  255};
  std::memcpy(out.data() + 240, options, sizeof options);
  return 300;
}

task<void> serve(net::stack& st, exec::executor& ex, slow_server& server) {
  auto socket = st.udp_bind(dhcp::server_port);
  fixed_buffer_pool<2048, 8> pool;
  while (!server.stop.requested()) {
    auto got = co_await socket.receive_from(pool.try_acquire(), server.stop.token());
    if (!got.status)
      co_return;
    const io::ipv4_address from = got.status->source.address();
    if (!from.is_any() && (from.value & 0xffffff00u) != (addr(1).value & 0xffffff00u)) {
      ++server.dropped;
      continue;
    }
    const auto message = dhcp::parse(got.buffer.bytes());
    if (!message || !message->type)
      continue;
    server.seen.push_back({*message->type, from});
    io::ipv4_endpoint to{io::ipv4_address::broadcast(), dhcp::client_port};
    dhcp::message_type answer = dhcp::message_type::ack;
    if (*message->type == dhcp::message_type::discover) {
      answer = dhcp::message_type::offer;
      co_await ex.sleep_for(offer_delay);
    } else if (*message->type != dhcp::message_type::request) {
      continue;
    } else if (!message->ciaddr.is_any()) {
      to = {message->ciaddr, dhcp::client_port}; // a renewal: unicast
    }
    lease out = pool.try_acquire();
    out.commit(write_reply(out.spare(), *message, answer));
    (void)co_await socket.send_to(std::move(out), to);
  }
}

// The stack's DHCP adapter asking for BROADCAST until it binds (a link-local host's way).
struct link_local_dhcp_host : net::dhcp_host_adapter {
  using dhcp_host_adapter::dhcp_host_adapter;
  bool leased = false;
  void bind(const dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease), leased = true;
  }
  [[nodiscard]] bool broadcast_replies() const noexcept { return !leased; }
};

// Binds the link-local address once the server has seen the first DISCOVER: before its
// OFFER, which the server holds back.
task<void> claim_after_discover(exec::executor& ex, const slow_server& server,
                                net::link_local_host_adapter& agent, io::cancel_token stop) {
  while (!stop.requested() && server.seen.empty())
    co_await ex.sleep_for(milliseconds(10));
  if (!stop.requested())
    agent.bind(link_local);
}

// The slow server and a client on `Host`: the link-local one, or the stack's plain adapter.
template <class Host>
struct dhcp_world {
  using client_type = dhcp::client<net::legacy::udp_socket, exec::executor, Host>;
  dhcp_world() = default;
  dhcp_world(const dhcp_world&) = delete;
  dhcp_world& operator=(const dhcp_world&) = delete;
  ~dhcp_world() {
    stop.request_cancel();
    (void)network.run_until([] { return false; }, seconds(10));
    server.stop.request_cancel();
    (void)network.run_until([] { return false; }, milliseconds(10));
  }

  net::testing::sim_network network{7};
  net::testing::sim_host& server_host = network.add_host(1);
  net::testing::sim_host& client_host = network.add_host(2, false);
  slow_server server;
  fixed_buffer_pool<2048, 8> pool;
  net::legacy::udp_socket socket = *net::legacy::udp_bind(client_host.net, dhcp::client_port);
  Host host{client_host.net};
  net::link_local_host_adapter agent{client_host.net};
  io::cancel_source stop;
  client_type client{socket, network.ex,
                     host,   client_host.net.mac(),
                     pool,   dhcp::config{.seed = random::key{0x6468, 0x6c6c}}};
};
} // namespace

TEST_CASE("dhcp: on a host holding a link-local address, the messages with ciaddr 0 leave from "
          "0.0.0.0 and the lease comes; a renewal leaves from the lease (RFC 2131 4.1)") {
  CHECK(dhcp::unspecified_source<net::legacy::udp_socket>);
  dhcp_world<link_local_dhcp_host> world;
  world.network.ex.spawn(serve(world.server_host.net, world.network.ex, world.server));
  world.network.ex.spawn(
      claim_after_discover(world.network.ex, world.server, world.agent, world.stop.token()));
  world.network.ex.spawn(world.client.run(world.stop.token()));
  // The link-local address is bound before the OFFER comes.
  REQUIRE(world.network.run_until(
      [&] { return world.client_host.net.interface().address == link_local; }, seconds(5)));
  CHECK(world.server.sources(dhcp::message_type::request).empty());
  REQUIRE(world.network.run_until([&] { return world.client.current() == dhcp::state::bound; },
                                  seconds(30)));
  CHECK(world.client_host.net.interface().address == addr(leased_host));
  CHECK_EQ(world.server.dropped, 0u);
  const auto discovers = world.server.sources(dhcp::message_type::discover);
  REQUIRE(!discovers.empty());
  CHECK(std::ranges::all_of(discovers, [](io::ipv4_address a) { return a.is_any(); }));
  // The REQUEST, sent while the interface held the link-local address.
  const std::vector<io::ipv4_address> unspecified{io::ipv4_address{}};
  CHECK(world.server.sources(dhcp::message_type::request) == unspecified);
  // T1 (60 s): the renewal is unicast from the leased address, and acknowledged.
  REQUIRE(world.network.run_until(
      [&] { return world.server.sources(dhcp::message_type::request).size() == 2; }, seconds(80)));
  CHECK(world.server.sources(dhcp::message_type::request)[1] == addr(leased_host));
  REQUIRE(world.network.run_until([&] { return world.client.current() == dhcp::state::bound; },
                                  seconds(5)));
  CHECK_EQ(world.client.stats().renewals, 1u);
  CHECK_EQ(world.client.stats().acks, 2u);
}

TEST_CASE("dhcp: on a host that is not a broadcast host, INIT-REBOOT's REQUEST after the "
          "link returns leaves from 0.0.0.0, not from the lease it confirms (RFC 2131 4.1)") {
  CHECK(!dhcp::broadcast_host<net::dhcp_host_adapter>);
  dhcp_world<net::dhcp_host_adapter> world;
  world.network.ex.spawn(serve(world.server_host.net, world.network.ex, world.server));
  world.network.ex.spawn(world.client.run(world.stop.token()));
  REQUIRE(world.network.run_until([&] { return world.client.current() == dhcp::state::bound; },
                                  seconds(30)));
  const std::vector<io::ipv4_address> selecting{io::ipv4_address{}};
  REQUIRE(world.server.sources(dhcp::message_type::request) == selecting);
  world.client.link_changed(false);
  world.client.link_changed(true);
  REQUIRE(world.network.run_until(
      [&] { return world.server.sources(dhcp::message_type::request).size() == 2; }, seconds(5)));
  // Sent while the interface held the lease.
  CHECK(world.client_host.net.interface().address == addr(leased_host));
  CHECK(world.server.sources(dhcp::message_type::request)[1].is_any());
  CHECK_EQ(world.server.dropped, 0u);
  REQUIRE(world.network.run_until([&] { return world.client.current() == dhcp::state::bound; },
                                  seconds(5)));
  CHECK_EQ(world.client.stats().reboots, 1u);
  CHECK_EQ(world.client.stats().acks, 2u);
}

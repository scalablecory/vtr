// The link-local agent on the native stack (netstack's link_local_host_adapter) in the
// simulator: hosts on one segment with no DHCP claim distinct 169.254/16 addresses, reach
// each other on-link, pass over an address in use, replace one lost to another host
// (RFC 3927 2.2 to 2.6), and broadcast their ARP replies (2.5) through
// attach_device<broadcast_link_local_arp>.
#include <algorithm>
#include <cstdint>
#include <span>

#include <vtr/ethernet/ethernet.hpp>
#include <vtr/linklocal/agent.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::testing::sim_network;

namespace {

using agent_t = linklocal::agent<exec::executor, net::link_local_host_adapter>;

linklocal::engine_config config_for(const net::stack& s, std::uint64_t seed) {
  return {.seed = random::key{seed, ~seed}, .mac = s.mac()};
}

struct claimant;
task<void> drive(claimant& c);

// A host's agent, its adapter and its stop, with the stack's address-lost hook sending it
// on to the next candidate. The destructor stops the agent and runs the network until its
// task has ended.
struct claimant {
  claimant(sim_network& n, sim_network::host_type& h, std::uint64_t seed)
      : net(&n), host(h.net), agent(n.ex, host, config_for(h.net, seed)) {
    h.net.set_address_lost_hook([](void* ctx) noexcept { static_cast<agent_t*>(ctx)->lost(); },
                                &agent);
    n.ex.spawn(drive(*this));
  }
  claimant(const claimant&) = delete;
  claimant& operator=(const claimant&) = delete;
  ~claimant() {
    stop.request_cancel();
    (void)net->run_until([this] { return done; }, time::seconds(1));
  }
  sim_network* net;
  net::link_local_host_adapter host;
  agent_t agent;
  io::cancel_source stop;
  bool done = false; // the agent's run() returned
};

task<void> drive(claimant& c) {
  co_await c.agent.run(c.stop.token());
  c.done = true;
}

bool bound(const claimant& c) { return c.agent.state().current() == linklocal::state::bound; }

// Counts the ARP replies from `sender` sent as link-layer broadcast that reach `port` (a
// bare NIC on the segment, no stack), until `stop`.
task<void> count_broadcast_replies(sim::packet_port& port, io::ipv4_address sender, unsigned* out,
                                   io::cancel_token stop, bool* ended) {
  fixed_buffer_pool<2048, 4> pool;
  while (!stop.requested()) {
    auto c = co_await port.receive(pool.try_acquire(), stop);
    if (!c.status)
      break;
    const std::span<const std::byte> f = c.buffer.bytes();
    if (f.size() < 32 || f[12] != std::byte{0x08} || f[13] != std::byte{0x06} ||
        f[21] != std::byte{2})
      continue;
    const io::ipv4_address from = io::ipv4_address::from_octets(
        std::to_integer<std::uint8_t>(f[28]), std::to_integer<std::uint8_t>(f[29]),
        std::to_integer<std::uint8_t>(f[30]), std::to_integer<std::uint8_t>(f[31]));
    bool broadcast = true;
    for (std::size_t i = 0; i < 6; ++i)
      broadcast &= f[i] == std::byte{0xff};
    if (from == sender && broadcast)
      ++*out;
  }
  *ended = true;
}

// Sends one datagram from `from` to `to`'s port 9 and waits up to 5 s for it there.
task<void> exchange(exec::executor& ex, net::stack& from, net::stack& to, bool* delivered) {
  auto rx = to.udp_bind(9);
  auto tx = from.udp_bind(1000);
  fixed_buffer_pool<2048, 4> pool;
  vtr::lease out = pool.try_acquire();
  out.append(4);
  (void)co_await tx.send_to(std::move(out), {to.interface().address, 9});
  io::cancel_source give_up;
  const exec::executor::deadline bound(ex, give_up, ex.now() + time::seconds(5));
  auto c = co_await rx.receive_from(pool.try_acquire(), give_up.token());
  *delivered = c.status && c.buffer.bytes().size() == 4;
}

} // namespace

TEST_CASE("linklocal-stack: two hosts without DHCP claim distinct on-link addresses and talk") {
  sim_network n(11);
  auto& a = n.add_host(1, false);
  auto& b = n.add_host(2, false);
  sim::packet_port watcher(n.seg, {{0x02, 0, 0, 0, 0, 0x30}});
  claimant ca(n, a, 1);
  claimant cb(n, b, 2);
  REQUIRE(n.run_until([&] { return bound(ca) && bound(cb); }, time::seconds(30)));
  CHECK(a.net.interface().address == linklocal::first_candidate(a.net.mac()));
  CHECK(b.net.interface().address == linklocal::first_candidate(b.net.mac()));
  CHECK(a.net.interface().address != b.net.interface().address);
  CHECK(linklocal::is_link_local(a.net.interface().address));
  CHECK_EQ(a.net.interface().prefix_length, 0);
  CHECK(a.net.interface().gateway.is_any());

  net::attach_device<&linklocal::broadcast_link_local_arp>(a.net, a.port);
  unsigned replies = 0;
  bool watch_ended = false;
  io::cancel_source stop_watch;
  n.ex.spawn(count_broadcast_replies(watcher, a.net.interface().address, &replies,
                                     stop_watch.token(), &watch_ended));
  bool delivered = false;
  REQUIRE(n.run(exchange(n.ex, b.net, a.net, &delivered), time::seconds(10)));
  CHECK(delivered);
  CHECK(replies >= 1u); // a's reply to b's ARP request reached a third NIC (RFC 3927 2.5)
  stop_watch.request_cancel();
  REQUIRE(n.run_until([&] { return watch_ended; }, time::seconds(1)));
}

TEST_CASE("linklocal-stack: another host's probe for the candidate is a conflict") {
  sim_network n(15);
  auto& a = n.add_host(1, false);
  sim::packet_port other(n.seg, {{0x02, 0, 0, 0, 0, 0x31}});
  claimant ca(n, a, 1);
  const io::ipv4_address first = linklocal::first_candidate(a.net.mac());
  REQUIRE(n.run_until([&] { return ca.agent.state().current() == linklocal::state::probing; },
                      time::seconds(5)));
  // An ARP probe (sender address zero) for the same address from another MAC (2.2.1).
  fixed_buffer_pool<2048, 2> pool;
  vtr::lease frame = pool.try_acquire();
  const std::span<std::byte> bytes = frame.append(60);
  std::fill(bytes.begin(), bytes.end(), std::byte{0});
  ethernet::write(bytes, {io::mac_address::broadcast(), other.mac(), ethernet::type_arp});
  ethernet::write_arp(bytes.subspan(ethernet::header_size),
                      {ethernet::arp_op::request, other.mac(), {}, {}, first});
  REQUIRE(other.try_transmit(std::move(frame)));
  REQUIRE(n.run_until([&] { return bound(ca); }, time::seconds(30)));
  CHECK(a.net.interface().address != first);
  CHECK_EQ(ca.agent.state().stats().conflicts, 1u);
}

TEST_CASE("linklocal-stack: an address another host uses is passed over") {
  sim_network n(12);
  auto& a = n.add_host(1, false);
  const io::ipv4_address taken = linklocal::first_candidate(a.net.mac());
  auto& b = n.add_host(2, ip::interface_config{taken, 16, {}});
  claimant ca(n, a, 1);
  REQUIRE(n.run_until([&] { return bound(ca); }, time::seconds(30)));
  CHECK(a.net.interface().address != taken);
  CHECK(linklocal::is_link_local(a.net.interface().address));
  CHECK_EQ(ca.agent.state().stats().conflicts, 1u);
  CHECK(b.net.interface().address == taken); // b never lost it
}

TEST_CASE("linklocal-stack: an address lost to a host that claims it is replaced (RFC 3927 2.5)") {
  sim_network n(13);
  auto& a = n.add_host(1, false);
  auto& b = n.add_host(2, false);
  claimant ca(n, a, 1);
  REQUIRE(n.run_until([&] { return bound(ca); }, time::seconds(30)));
  const io::ipv4_address first = a.net.interface().address;
  // b takes a's address without probing: two announcements 2 s apart, the second inside
  // a's DEFEND_INTERVAL after its defence.
  b.net.configure({first, 16, {}});
  REQUIRE(n.run_until([&] { return a.net.address_lost() || a.net.interface().address != first; },
                      time::seconds(10)));
  REQUIRE(
      n.run_until([&] { return bound(ca) && a.net.interface().configured(); }, time::seconds(30)));
  CHECK(a.net.interface().address != first);
  CHECK(linklocal::is_link_local(a.net.interface().address));
  CHECK_EQ(ca.agent.state().stats().claimed, 2u);
  CHECK_EQ(ca.agent.state().stats().conflicts, 1u);
}

TEST_CASE("linklocal-stack: a DHCP client's probe while the agent probes: each series its own "
          "(RFC 5227 2.1.1, RFC 3927 2.2)") {
  sim_network n(16);
  auto& host = n.add_host(1, false);
  sim::packet_port other(n.seg, {{0x02, 0, 0, 0, 0, 0x32}});
  claimant ca(n, host, 1);
  const io::ipv4_address candidate = linklocal::first_candidate(host.net.mac());
  const io::ipv4_address leased = net::testing::addr(1);
  REQUIRE(n.run_until([&] { return ca.agent.state().stats().probes == 1u; }, time::seconds(5)));
  // A DHCP client probes its acknowledged address through its own share of the series.
  net::probe_series dhcp(host.net);
  dhcp.probe(leased);
  CHECK(!dhcp.conflict()); // the agent's series' verdict is not the client's
  const std::uint64_t probes = ca.agent.state().stats().probes;
  // Another host answers for the lease's address: the client's series sees it.
  fixed_buffer_pool<2048, 2> pool;
  vtr::lease frame = pool.try_acquire();
  const std::span<std::byte> bytes = frame.append(60);
  std::fill(bytes.begin(), bytes.end(), std::byte{0});
  ethernet::write(bytes, {io::mac_address::broadcast(), other.mac(), ethernet::type_arp});
  ethernet::write_arp(bytes.subspan(ethernet::header_size),
                      {ethernet::arp_op::reply, other.mac(), leased, {}, leased});
  REQUIRE(other.try_transmit(std::move(frame)));
  // The client's three probes, 1 to 2 s apart: the agent sends none of its own meanwhile.
  for (int i = 0; i < 2; ++i) {
    REQUIRE(n.run_until([] { return false; }, time::milliseconds(1500)) == false);
    dhcp.probe(leased);
  }
  REQUIRE(n.run_until([] { return false; }, time::seconds(2)) == false);
  CHECK(dhcp.conflict());
  CHECK(host.net.probing() == leased);
  CHECK_EQ(ca.agent.state().stats().probes, probes);
  CHECK(ca.agent.state().stats().interrupted >= 1u);
  CHECK(!bound(ca));
  dhcp.done();
  // Then the agent probes the same candidate again from the start and claims it: the
  // client's conflict was not its own.
  REQUIRE(n.run_until([&] { return bound(ca); }, time::seconds(15)));
  CHECK(host.net.interface().address == candidate);
  CHECK_EQ(ca.agent.state().stats().conflicts, 0u);
  CHECK(ca.agent.state().stats().probes >= probes + 3u);
}

TEST_CASE("linklocal-stack: stopping the agent drops its address, but not a lease that "
          "replaced it") {
  sim_network n(14);
  auto& a = n.add_host(1, false);
  {
    claimant ca(n, a, 1);
    REQUIRE(n.run_until([&] { return bound(ca); }, time::seconds(30)));
    ca.stop.request_cancel();
    REQUIRE(n.run_until([&] { return ca.agent.state().current() == linklocal::state::idle; },
                        time::seconds(1)));
    CHECK(!a.net.interface().configured());
  }
  {
    claimant ca(n, a, 1);
    REQUIRE(n.run_until([&] { return bound(ca); }, time::seconds(30)));
    const ip::interface_config lease{net::testing::addr(1), 24, {}};
    a.net.configure(lease); // a DHCP lease arrives
    ca.stop.request_cancel();
    REQUIRE(n.run_until([&] { return ca.agent.state().current() == linklocal::state::idle; },
                        time::seconds(1)));
    CHECK(a.net.interface().address == lease.address);
    CHECK_EQ(a.net.interface().prefix_length, 24);
  }
}

// net_config_test: any_address, which takes a server's address and stands in with one of the
// machine's own.
#include "address_history.hpp"

#include <cstring>
#include <vtr/core/failure.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/linklocal/engine.hpp>
#include <vtr/net_config/any_address.hpp>
#include <vtr/net_config/testing/office.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::address_state;
using net::address_trouble;
using net::any_address;
using net::testing::addr;
using net::testing::manner;
using net::testing::office;
using time::seconds;
using history = address_history<any_address, address_state>;

namespace {
constexpr random::key secret{1, 2};

struct lab {
  net::testing::office office;
  any_address address{office.machine, office.card, office.loop, {.seed = secret}};
  history heard;
  io::cancel_source stop;
  void start() { office.loop.spawn(heard.follow(address, office.loop, stop.token())); }
  bool end() {
    stop.request_cancel();
    return office.run_to_the_end();
  }
};
bool own(const address_state& state) {
  return linklocal::is_link_local(state.address) && !state.from_server;
}
} // namespace

TEST_CASE("net-config: a server's address comes first, and none of the machine's own is tried") {
  lab t;
  t.start();
  t.office.run_for(seconds(60));
  CHECK(t.address.now().address == addr(50));
  CHECK(t.address.now().from_server);
  CHECK_EQ(t.heard.addresses().size(), 1u);
  CHECK(t.end());
  CHECK_EQ(t.office.dhcp.releases, 1u);
}

TEST_CASE("net-config: a machine alone gives itself an address after its patience, and goes on "
          "asking") {
  lab t;
  t.office.dhcp.now = manner::silent;
  t.start();
  t.office.run_for(seconds(10));
  CHECK(t.address.now().address.is_any());
  t.office.run_for(seconds(10));
  const address_state now = t.address.now();
  CHECK(own(now));
  CHECK(now.address == linklocal::first_candidate(t.office.machine.mac()));
  CHECK(t.office.machine.interface().address == now.address);
  CHECK(now.trouble == address_trouble::silence); // why it is not a server's
  CHECK(now.name_servers.empty());
  const unsigned asked = t.office.dhcp.discovers;
  t.office.run_for(seconds(200));
  CHECK(t.office.dhcp.discovers > asked);
  CHECK(t.end());
  CHECK(t.office.machine.interface().address.is_any());
}

TEST_CASE("net-config: a server's address takes the place of the machine's own, and the other way "
          "round") {
  lab t;
  t.office.dhcp.now = manner::silent;
  t.start();
  t.office.run_for(seconds(60));
  REQUIRE(own(t.address.now()));
  t.office.dhcp.now = manner::honest;
  t.office.run_for(seconds(100));
  CHECK(t.address.now().address == addr(50));
  CHECK(t.address.now().from_server);
  CHECK(t.office.machine.interface().address == addr(50));
  // The server dies. The lease ends, and after its patience the machine helps itself.
  t.office.dhcp.now = manner::silent;
  t.office.run_for(seconds(3600));
  CHECK(own(t.address.now()));
  CHECK(t.office.machine.interface().address == t.address.now().address);
  CHECK(t.heard.had(address_trouble::lease_over));
  const auto all = t.heard.addresses();
  REQUIRE(all.size() == 3u); // each once: no address in between
  CHECK(all[0] == all[2]);
  CHECK(t.end());
}

TEST_CASE("net-config: an address of the machine's own that another takes is replaced by "
          "another of its own") {
  lab t;
  t.office.dhcp.now = manner::silent;
  t.start();
  t.office.run_for(seconds(30));
  const io::ipv4_address first = t.address.now().address;
  REQUIRE(linklocal::is_link_local(first));
  t.office.network.add_host(77, false).net.configure({first, 0, {}});
  t.office.run_for(seconds(2));
  CHECK(t.address.now().address.is_any());
  t.office.run_for(seconds(30));
  CHECK(own(t.address.now()));
  CHECK(!(t.address.now().address == first));
  CHECK(t.end());
}

TEST_CASE("net-config: a server's address that another takes is asked for anew, not replaced by "
          "the machine's own") {
  lab t;
  t.start();
  t.office.run_for(seconds(20));
  t.office.dhcp.next = addr(60);
  t.office.network.add_host(77, false).net.configure({addr(50), 24, {}});
  t.office.run_for(seconds(9));
  CHECK(t.address.now().address == addr(60));
  CHECK_EQ(t.heard.addresses().size(), 2u);
  CHECK(t.end());
}

TEST_CASE("net-config: in another network without a server the machine helps itself") {
  lab t;
  t.start();
  t.office.run_for(seconds(20));
  t.office.dhcp.now = manner::silent;
  t.address.cable_in();
  t.office.run_for(seconds(30));
  CHECK(own(t.address.now()));
  // And an address of its own stays when the cable is moved.
  const io::ipv4_address mine = t.address.now().address;
  t.address.cable_in();
  t.office.run_for(time::milliseconds(500));
  CHECK(t.address.now().address == mine);
  CHECK(t.end());
}

TEST_CASE("net-config: with an address of its own a machine asks the server to answer to all") {
  lab t;
  t.office.dhcp.now = manner::silent;
  t.start();
  t.office.run_for(seconds(60));
  REQUIRE(own(t.address.now()));
  CHECK(t.office.dhcp.wants_broadcast);
  t.office.dhcp.now = manner::honest;
  t.office.run_for(seconds(3600)); // it has renewed its lease, at the leased address
  CHECK(t.address.now().from_server);
  CHECK(!t.office.dhcp.wants_broadcast);
  CHECK(t.end());
}

namespace {
// Counts the ARP replies from `sender` that come to all: `card` is not whom they answer.
task<void> count_replies(sim::packet_port& card, io::ipv4_address sender, io::cancel_token stop,
                         unsigned& count) {
  fixed_buffer_pool<2048, 2> buffers;
  while (true) {
    const auto got = co_await card.receive(buffers.try_acquire(), stop);
    if (!got.status)
      co_return;
    const std::span<const std::byte> frame = got.buffer.bytes();
    const auto header = ethernet::parse(frame);
    if (!header || header->type != ethernet::type_arp || !header->destination.is_broadcast())
      continue;
    const auto arp = ethernet::parse_arp(frame.subspan(ethernet::header_size));
    count += arp && arp->op == ethernet::arp_op::reply && arp->sender_ip == sender ? 1 : 0;
  }
}
} // namespace

TEST_CASE("net-config: ARP answers from an address of the machine's own go to all "
          "(RFC 3927 2.5)") {
  lab t;
  t.office.dhcp.now = manner::silent;
  t.start();
  t.office.run_for(seconds(30));
  const io::ipv4_address mine = t.address.now().address;
  sim::packet_port watcher(t.office.network.seg, {{0x02, 0, 0, 0, 0, 0x30}});
  unsigned replies = 0;
  io::cancel_source stop_watch;
  t.office.loop.spawn(count_replies(watcher, mine, stop_watch.token(), replies));
  sim::packet_port asker(t.office.network.seg, {{0x02, 0, 0, 0, 0, 0x31}});
  fixed_buffer_pool<2048, 2> buffers;
  vtr::lease frame = buffers.try_acquire();
  const std::span<std::byte> bytes = frame.append(60);
  std::memset(bytes.data(), 0, bytes.size());
  ethernet::write(bytes, {io::mac_address::broadcast(), asker.mac(), ethernet::type_arp});
  ethernet::write_arp(bytes.subspan(ethernet::header_size),
                      {ethernet::arp_op::request,
                       asker.mac(),
                       io::ipv4_address::from_octets(169, 254, 9, 9),
                       {},
                       mine});
  REQUIRE(asker.try_transmit(std::move(frame)));
  t.office.run_for(seconds(1));
  CHECK_EQ(replies, 1u);
  stop_watch.request_cancel();
  CHECK(t.end());
}

TEST_CASE("net-config: a patience of zero helps itself at once, and a negative one is refused") {
  office office;
  bool refused = false;
  try {
    any_address address(office.machine, office.card, office.loop,
                        {.seed = secret, .patience = seconds(-1)});
  } catch (const invalid_argument&) {
    refused = true;
  }
  CHECK(refused);
  // With no patience at all it helps itself at once.
  office.dhcp.now = manner::silent;
  any_address address(office.machine, office.card, office.loop,
                      {.seed = secret, .patience = time::duration::zero()});
  io::cancel_source stop;
  office.loop.spawn(address.run(stop.token()));
  office.run_for(seconds(8));
  CHECK(own(address.now()));
  stop.request_cancel();
  CHECK(office.run_to_the_end());
}

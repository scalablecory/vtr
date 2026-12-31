// stack::next_connect_from: a connection's local port is one by which a card's rule brings the
// answers to the core that opened it.
#include "ipv6_test.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <vtr/net/receive_spread.hpp>
#include <vtr/random/entropy.hpp>

namespace {
net::receive_spread rule_for(std::uint16_t cores, std::uint64_t seed = 7) {
  net::receive_spread::key_type key;
  VTR_ASSERT(net::receive_spread::draw_key(random::seeded_source{seed}, key));
  return {key, cores};
}

const std::array<io::ipv6_endpoint, 2> peers{
    io::ipv6_endpoint{io::ipv4_endpoint{net::testing::addr(1), 5432}},
    io::ipv6_endpoint{peer_ll, 5432}};

std::vector<std::uint16_t> local_ports(const net::stack& on) {
  std::vector<std::uint16_t> all;
  on.for_each_connection([&](const tcp::connection&, io::ipv4_endpoint local, io::ipv4_endpoint) {
    all.push_back(local.port());
  });
  return all;
}
// The local port of the connect to `to` that follows the call. It is given up at once.
std::uint16_t opens(net::stack& on, io::ipv6_endpoint to, const net::receive_spread& rule,
                    int core) {
  on.next_connect_from(to, rule, core);
  auto connect = on.tcp6_connect(to);
  VTR_ASSERT(!connect.await_ready());
  return local_ports(on).back();
}
// Whose the answers to a connection from `port` are.
int answers_to(lab& t, const net::receive_spread& rule, std::uint16_t port, io::ipv6_endpoint to) {
  const io::ipv6_address ours =
      to.is_v4() ? io::ipv6_endpoint{io::ipv4_endpoint{t.h.net.interface().address, 0}}.address()
                 : t.ll();
  const std::size_t from = to.is_v4() ? 12 : 0;
  const io::ipv6_address theirs = to.address();
  return rule.core_at(rule.hash(reinterpret_cast<const std::byte*>(theirs.bytes.data()) + from,
                                reinterpret_cast<const std::byte*>(ours.bytes.data()) + from,
                                16 - from, to.port(), port));
}
} // namespace

TEST_CASE("connect_from: the answers to a connection come to the core that opened it") {
  lab t;
  REQUIRE(t.link_local_up());
  for (std::uint64_t seed = 0; seed < 40; ++seed) {
    const int cores = std::array{2, 3, 4, 8}[seed % 4];
    const net::receive_spread rule = rule_for(static_cast<std::uint16_t>(cores), seed);
    for (const io::ipv6_endpoint& to : peers)
      for (int i = 0; i < 50; ++i) {
        const std::uint16_t port = opens(t.h.net, to, rule, i % cores);
        CHECK(port >= 49152);
        CHECK_EQ(answers_to(t, rule, port, to), i % cores);
      }
  }
}

TEST_CASE("connect_from: without the call they come to every core") {
  lab t;
  REQUIRE(t.link_local_up());
  const net::receive_spread rule = rule_for(4);
  for (const io::ipv6_endpoint& to : peers) {
    std::array<int, 4> seen{};
    for (int i = 0; i < 200; ++i) {
      auto connect = t.h.net.tcp6_connect(to);
      REQUIRE(!connect.await_ready());
      ++seen[static_cast<std::size_t>(answers_to(t, rule, local_ports(t.h.net).back(), to))];
    }
    for (const int each : seen)
      CHECK(each > 20);
  }
}

TEST_CASE("connect_from: a port whose connection still lives is not taken again") {
  int before_another = 0; // held ports whose next one is the other core's: a search must go on
  for (std::uint64_t seed = 0; seed < 6; ++seed) {
    lab t;
    REQUIRE(t.link_local_up());
    const net::receive_spread rule = rule_for(2, seed);
    for (const io::ipv6_endpoint& to : peers) {
      t.h.net.next_connect_from(to, rule, 1);
      auto first = t.h.net.tcp6_connect(to);
      REQUIRE(!first.await_ready());
      REQUIRE(local_ports(t.h.net).size() == 1);
      const std::uint16_t held = local_ports(t.h.net)[0];
      before_another += answers_to(t, rule, static_cast<std::uint16_t>(held + 1), to) != 1;
      // More than there are ports of one core: the search goes once round.
      int again = 0, wrong = 0;
      for (int i = 0; i < 9000; ++i) {
        t.h.net.next_connect_from(to, rule, 1);
        auto next = t.h.net.tcp6_connect(to);
        REQUIRE(!next.await_ready());
        const auto all = local_ports(t.h.net);
        REQUIRE(all.size() == 2);
        again += all[0] == all[1];
        wrong += answers_to(t, rule, all[0] == held ? all[1] : all[0], to) != 1;
      }
      CHECK_EQ(again, 0);
      CHECK_EQ(wrong, 0);
    }
  }
  CHECK(before_another > 0);
}

TEST_CASE("connect_from: when no port would do, the connection has any") {
  lab t;
  REQUIRE(t.link_local_up());
  const net::receive_spread rule = rule_for(4);
  for (const io::ipv6_endpoint& to : peers)
    CHECK(opens(t.h.net, to, rule, 4) >= 49152); // a core that the rule never names
}

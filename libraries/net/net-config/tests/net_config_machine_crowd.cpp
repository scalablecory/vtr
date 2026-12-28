// A machine that looks up many names at once: each has its answer, and the machine keeps sockets
// for its other work.
#include "machine_lab.hpp"
#include <algorithm>
#include <format>
#include <string>
#include <vector>

namespace {
struct one_lookup {
  dns::status code = dns::status::server_failure;
  double seconds = 0;
};
struct crowd {
  machine_type& net;
  std::vector<one_lookup> ended;
  std::size_t left = 0;
};
task<void> look_up(crowd& in, machine_type::resolver_type& names, std::size_t which,
                   std::string name, time::duration limit) {
  const time::instant before = in.net.loop().now();
  const auto found = co_await names.resolve(name, dns::family::ipv4, limit);
  in.ended[which] = {found.code, since(in.net, before)};
  --in.left;
}
struct seen {
  std::size_t found = 0;
  double longest = 0;
  bool socket_free = false; // for something else, while the lookups wait
};
// So many names at once, or one name so often, once the machine has its address.
task<seen> looks_up(machine_type& net, std::size_t count, bool one_name, time::duration limit) {
  auto names = net.resolver();
  (void)co_await names.resolve("first.example", dns::family::ipv4, io::cancel_token{});
  crowd all{net, std::vector<one_lookup>(count), count};
  for (std::size_t i = 0; i < count; ++i)
    net.loop().spawn(
        look_up(all, names, i, std::format("name{}.example", one_name ? 0 : i), limit));
  seen told;
  try {
    (void)co_await net.loop().sleep_for(1_ms);
    CHECK_EQ(all.left, count);
    const auto other = net.tcp_ip().udp6_bind(0);
    told.socket_free = other.valid();
  } catch (const out_of_space&) {
  }
  while (all.left != 0)
    (void)co_await net.loop().sleep_for(10_ms);
  for (const one_lookup& each : all.ended) {
    told.found += each.code == dns::status::ok ? 1 : 0;
    told.longest = std::max(told.longest, each.seconds);
  }
  co_return told;
}
// An office whose name server is 5 ms away. The office's machines have a queue of eight datagrams
// for each socket, so what comes there in one instant is lost from the ninth on: it is a little
// spread, as by any real network.
struct office_far_away : office_machine {
  explicit office_far_away(const net::machine_config& config = {}) : office_machine(config) {
    office.name_server.any_other = net::testing::addr(77);
    office.network.seg.config().latency = 5_ms;
    office.network.seg.config().jitter = 2_ms;
  }
  seen look_up_at_once(std::size_t count, bool one_name = false, time::duration limit = 100_s) {
    return net::run(net, [=](auto& on) { return looks_up(on, count, one_name, limit); });
  }
};
} // namespace

TEST_CASE("machine: a hundred names at once are all found, a thousand too, and a socket is left") {
  struct one_crowd {
    std::size_t count;
    double longest; // the way there and back, and from the 65th on half a millisecond for each
  };
  for (const auto [count, longest] :
       {one_crowd{1, 0.015}, one_crowd{12, 0.015}, one_crowd{13, 0.015}, one_crowd{64, 0.015},
        one_crowd{100, 0.033}, one_crowd{1000, 0.483}}) {
    office_far_away in;
    const seen told = in.look_up_at_once(count);
    CHECK_EQ(told.found, count);
    CHECK(told.longest < longest);
    CHECK(told.socket_free);
  }
}

TEST_CASE("machine: its lookups take all its sockets but four, and one at least") {
  CHECK_EQ(net::detail::ports_for_names(16), 12u);
  CHECK_EQ(net::detail::ports_for_names(5), 1u);
  CHECK_EQ(net::detail::ports_for_names(4), 1u);
  CHECK_EQ(net::detail::ports_for_names(0), 1u);
}

TEST_CASE("machine: with the fewest sockets that it may have, a hundred names at once are found "
          "through what is left of them") {
  office_far_away in({.limits = {.udp_sockets = 4}});
  const seen told = in.look_up_at_once(100);
  // One port, whose socket holds eight datagrams: of the first 64 answers, which come within 2 ms,
  // some may be lost, and are asked for again.
  CHECK_EQ(told.found, 100u);
  CHECK(told.longest < 7);
}

TEST_CASE("machine: a hundred lookups of one name ask its server once") {
  office_far_away in;
  const seen told = in.look_up_at_once(100, true);
  CHECK_EQ(told.found, 100u);
  CHECK(told.longest < 0.02);
  CHECK_EQ(in.office.name_server.queries, 2u); // the first one's, and this
}

TEST_CASE(
    "machine: a hundred lookups that a silent server leaves waiting each end at their limit") {
  office_far_away in;
  in.office.loop.spawn([](office_far_away& of) -> task<void> {
    while (of.office.name_server.queries == 0)
      (void)co_await of.office.loop.sleep_for(1_ms);
    of.office.name_server.mode = dns::testing::server_script::reply::silent;
  }(in));
  const seen told = in.look_up_at_once(100, false, 3_s);
  CHECK_EQ(told.found, 0u);
  CHECK(told.longest <= 3);
  CHECK(told.socket_free);
}

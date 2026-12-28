// A machine on a cable that loses frames: what a program that connects by name at its start
// meets, once for each seed; and an address whose confirmation comes late.
#include "machine_lab.hpp"
#include <array>
#include <vtr/sim/search.hpp>

namespace {
struct start {
  std::optional<net::connect_error> trouble;
  int right = 0; // of fifty questions on that connection
};
task<start> starts_and_asks(machine_type& net) {
  start made;
  auto names = net.resolver();
  try {
    auto open = co_await net::connect(net, names, "lab.example", lab_port);
    for (int i = 0; i < 50; ++i) {
      const bool good = co_await asks(open, static_cast<char>('!' + i));
      made.right += good ? 1 : 0;
    }
  } catch (const failure& failed) {
    using enum net::connect_error;
    for (const net::connect_error each : {names_silent, nobody_answers, no_address})
      if (failed.is(each))
        made.trouble = each;
    if (!made.trouble)
      throw;
  }
  co_return made;
}

// What the machine and the one that it connects to have.
enum class kinds : std::uint8_t {
  ipv4,
  both,
  ipv4_there, // a router gives the machine an IPv6 address, which is of no use to it here
};
void make(office_with_lab& in, kinds which, double loss) {
  if (which != kinds::ipv4)
    in.with_router();
  if (which == kinds::ipv4_there)
    in.office.name_server.hosts[1].address6 = {};
  in.office.network.seg.config().loss = loss;
}

// The whole start of a program, with `loss` of the frames of each direction gone.
void a_start(sim::trial& run, kinds which, double loss) {
  office_with_lab in({}, run.seed());
  run.watch(in.office.network.w);
  make(in, which, loss);
  const start made = net::run(in.net, starts_and_asks);
  run.must(!made.trouble, "it connects by name");
  run.must(made.right == 50, "each question has its answer: {} of 50", made.right);
}

// Of `runs` starts, how many did not connect. A connection that is there stays.
int failed_starts(int runs, kinds which, double loss) {
  int failed = 0;
  for (int seed = 1; seed <= runs; ++seed) {
    office_with_lab in({}, static_cast<std::uint64_t>(seed));
    make(in, which, loss);
    const start made = net::run(in.net, starts_and_asks);
    failed += made.trouble ? 1 : 0;
    CHECK_EQ(made.right, made.trouble ? 0 : 50);
  }
  return failed;
}

task<void> honest_later(office_with_lab& in, time::duration then) {
  (void)co_await in.office.loop.sleep_for(then, in.close.token());
  in.office.dhcp.now = manner::honest;
}
} // namespace

TEST_CASE("machine: a cable that loses one frame in a hundred costs time and nothing else") {
  for (const kinds which : {kinds::ipv4, kinds::both, kinds::ipv4_there})
    CHECK(sim::search(300, a_start, which, 0.01));
}

TEST_CASE("machine: with one frame in ten lost, one start in thirty fails at most, and no "
          "connection does") {
  // Three to five messages one after the other are lost then, now and again: DHCP's, a name
  // server's, or a connection's first, which has five seconds.
  for (const kinds which : {kinds::ipv4, kinds::both, kinds::ipv4_there})
    CHECK(failed_starts(300, which, 0.1) <= 10);
}

TEST_CASE("machine: with IPv6 there, a DHCP server that never confirms, or is silent, costs a "
          "connect to a name with an IPv6 address nothing") {
  const auto takes = [](kinds which, manner how) {
    office_with_lab in;
    make(in, which, 0);
    in.office.dhcp.now = how;
    const ending told = net::run(in.net, [](auto& on) { return try_name(on, "lab.example"); });
    CHECK(!told.error);
    return told.seconds;
  };
  for (const manner how : {manner::stops_short, manner::silent}) {
    // Without a DHCP server at all, what is left is the router's part.
    CHECK(takes(kinds::both, how) < 6);
    CHECK(takes(kinds::both, how) < takes(kinds::ipv4, manner::honest) + 1);
  }
}

TEST_CASE("machine: with IPv6 there, a name with an IPv4 address alone waits for a DHCP server as "
          "long as without, and a minute after the start no more") {
  for (const manner how : {manner::stops_short, manner::silent}) {
    office_with_lab in;
    make(in, kinds::ipv4_there, 0);
    in.office.dhcp.now = how;
    const auto told = net::run(in.net, [](auto& on) -> task<std::array<ending, 2>> {
      return [](machine_type& net) -> task<std::array<ending, 2>> {
        const ending first = co_await try_name(net, "lab.example");
        (void)co_await net.loop().sleep_for(20_s);
        const ending later = co_await try_name(net, "lab.example");
        co_return std::array{first, later};
      }(on);
    });
    for (const ending& each : told)
      CHECK(each.error == net::connect_error::no_address);
    CHECK(told[0].seconds >= 39);
    CHECK(told[0].seconds < 42);
    // One of the server's offers may be being tried just then.
    CHECK(told[1].seconds < 11);
  }
}

TEST_CASE("machine: with IPv6 there, a connect to an IPv4 address waits for a server that offered "
          "one and is slow to confirm it") {
  // The second question for the offered address is answered, or the third.
  for (const auto honest_after : {3_s, 6_s}) {
    office_with_lab in;
    make(in, kinds::ipv4_there, 0);
    in.office.dhcp.now = manner::stops_short;
    in.office.loop.spawn(honest_later(in, honest_after));
    const ending told = net::run(in.net, [](auto& on) { return try_name(on, "lab.example"); });
    CHECK(!told.error);
    CHECK_EQ(in.office.dhcp.requests, honest_after == 3_s ? 2u : 3u);
    CHECK(told.seconds > 6);
    CHECK(told.seconds < 20);
  }
}

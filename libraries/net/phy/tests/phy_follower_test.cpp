// link_follower against the simulated MDIO bus: the start, each way to lose a link and to get it
// back, how often it asks, the wait for a first link, and describe().
#include <vtr/core/panic.hpp>
#include <vtr/phy/link_follower.hpp>
#include <vtr/phy/testing/sim_mdio.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <string_view>

using namespace vtr;
using phy::testing::sim_mdio;
using time::instant;
using time::seconds;

namespace {
constexpr std::uint8_t at = 3;

instant second(std::int64_t n) { return instant{} + seconds(n); }

struct jumping_clock {
  instant time{};
  int sleeps = 0;
  instant now() const noexcept { return time; }
  void sleep_until(instant wake) {
    VTR_ASSERT(++sleeps < 10'000); // a wait without an end
    time = std::max(time, wake);
  }
};

// A port that is up after its first poll, at second 0.
struct followed {
  sim_mdio bus;
  phy::link_follower<phy::c22_phy<sim_mdio>> port{phy::c22_phy(bus, at)};
  std::optional<phy::link_status> first;
  followed() {
    bus.add_c22(at);
    first = port.poll({});
  }
};
} // namespace

TEST_CASE("a follower starts the PHY at its first poll and says that the link is up") {
  followed f;
  REQUIRE(f.first.has_value());
  CHECK(f.first->up);
  CHECK_EQ(f.first->mbps, 1000u);
  CHECK_EQ(f.bus.c22p[at].an_restarts, 1u);
  CHECK(f.port.link() == *f.first);
  CHECK(!f.port.trouble());
  CHECK(f.port.next_deadline() == second(1));
}

TEST_CASE("a follower never tells of the link that a PHY had before the follower started it") {
  sim_mdio bus;
  bus.add_c22(at); // which whoever ran before left with a link of 1000 Mb/s
  REQUIRE(phy::c22_phy(bus, at).start_autoneg().has_value());
  REQUIRE(phy::c22_phy(bus, at).status()->up);
  bus.c22p[at].an_waits = 30; // more accesses than a poll makes
  phy::link_follower port(phy::c22_phy(bus, at), {.offer = {.mbps1000 = false}});
  CHECK(!port.poll({}));
  CHECK(bus.c22p[at].an_pending > 0);
  bus.c22p[at].an_pending = 1;
  std::optional<phy::link_status> link;
  for (int s = 1; s <= 3 && !link; ++s)
    link = port.poll(second(s));
  REQUIRE(link.has_value());
  CHECK_EQ(link->mbps, 100u);
}

TEST_CASE("a follower offers what its options say") {
  sim_mdio bus;
  bus.add_c22(at);
  phy::link_follower port(phy::c22_phy(bus, at), {.offer = {.mbps1000 = false}});
  const auto link = port.poll({});
  REQUIRE(link.has_value());
  CHECK_EQ(link->mbps, 100u);
}

TEST_CASE("a poll before its time asks nothing, and one without a change says nothing") {
  followed f;
  f.bus.accesses = 0;
  CHECK(!f.port.poll(second(1) - time::nanoseconds(1)));
  CHECK_EQ(f.bus.accesses, 0);
  CHECK(!f.port.poll(second(1)));
  CHECK(f.bus.accesses > 0);
  CHECK(f.port.link().up);
}

TEST_CASE("a cable pulled and put in again is told once each") {
  followed f;
  f.bus.set_cable(at, false);
  const auto down = f.port.poll(second(1));
  REQUIRE(down.has_value());
  CHECK(!down->up);
  CHECK(!f.port.poll(second(2)));
  f.bus.set_cable(at, true);
  const auto up = f.port.poll(second(3));
  REQUIRE(up.has_value());
  CHECK(up->up);
  CHECK_EQ(f.bus.c22p[at].an_restarts, 1u); // the PHY negotiates by itself
}

TEST_CASE("a cable that was out between two polls is told: down, and up at the next") {
  followed f;
  f.bus.set_cable(at, false);
  f.bus.set_cable(at, true);
  const auto down = f.port.poll(second(1));
  REQUIRE(down.has_value());
  CHECK(!down->up);
  const auto up = f.port.poll(second(2));
  REQUIRE(up.has_value());
  CHECK(up->up);
}

TEST_CASE("a bus that hangs leaves the link as it was and is asked after 2, 4 and up to 64 s") {
  followed f;
  f.bus.fail_from = 0;
  instant now = second(1);
  for (const int wait : {2, 4, 8, 16, 32, 64, 64}) {
    CHECK(!f.port.poll(now));
    CHECK(f.port.trouble() == phy::error::bus);
    CHECK(f.port.link().up);
    CHECK_EQ(f.port.next_deadline() - now, seconds(wait));
    now = f.port.next_deadline();
  }
  f.bus.fail_from = -1;
  CHECK(!f.port.poll(now));
  CHECK(!f.port.trouble());
  CHECK_EQ(f.port.interval_seconds(), 1u);
}

TEST_CASE("a PHY that is gone is a link down, looked for each second, and started when back") {
  followed f;
  for (int round = 0; round < 3; ++round) {
    f.bus.c22p[at].present = false;
    const auto down = f.port.poll(f.port.next_deadline());
    REQUIRE(down.has_value());
    CHECK(!down->up);
    CHECK(f.port.trouble() == phy::error::absent);
    for (int i = 0; i < 100; ++i) {
      const instant now = f.port.next_deadline();
      CHECK(!f.port.poll(now));
      CHECK_EQ(f.port.next_deadline() - now, seconds(1));
    }
    f.bus.add_c22(at);
    const unsigned before = f.bus.c22p[at].an_restarts;
    bool up = false;
    for (int i = 0; i < 2 && !up; ++i)
      if (const auto link = f.port.poll(f.port.next_deadline()))
        up = link->up;
    CHECK(up);
    CHECK(!f.port.trouble());
    CHECK_EQ(f.bus.c22p[at].an_restarts, before + 1);
  }
}

TEST_CASE("a PHY that is not there at first is started when it comes") {
  sim_mdio bus;
  phy::link_follower port(phy::c22_phy(bus, at));
  CHECK(!port.poll({}));
  CHECK(port.trouble() == phy::error::absent);
  bus.add_c22(at);
  const auto link = port.poll(second(1));
  REQUIRE(link.has_value());
  CHECK(link->up);
}

TEST_CASE("a PHY that the program has started keeps its settings and its known link") {
  sim_mdio bus;
  bus.add_c22(at);
  phy::c22_phy started(bus, at);
  REQUIRE(started.force(100, true).has_value());
  REQUIRE(started.link_changed().has_value());
  phy::link_follower port(started, {.started = true});
  CHECK(port.link().up);
  CHECK(!port.poll({})); // it is as the program knows it
  CHECK_EQ(port.link().mbps, 100u);
  CHECK_EQ(bus.c22p[at].an_restarts, 0u);
}

TEST_CASE("a PHY that cannot negotiate is followed as it is, and the follower says so") {
  sim_mdio bus;
  bus.c22p[at].bmsr_caps = phy::c22::bmsr_100x_fd | 1u;
  bus.c22p[at].bmcr_default = phy::c22::bmcr_speed_lsb | phy::c22::bmcr_full_duplex;
  bus.add_c22(at);
  phy::link_follower port(phy::c22_phy(bus, at));
  const auto link = port.poll({});
  REQUIRE(link.has_value());
  CHECK_EQ(link->mbps, 100u);
  CHECK(port.trouble() == phy::error::unsupported);
  CHECK(!port.poll(second(1)));
  CHECK(port.trouble() == phy::error::unsupported);
  CHECK_EQ(port.interval_seconds(), 1u);
}

TEST_CASE("a clause 45 PHY is followed the same way, with and without negotiation") {
  for (const bool negotiates : {true, false}) {
    sim_mdio bus;
    if (!negotiates)
      bus.c45p[at].devices &= ~(1u << phy::mmd::an);
    bus.add_c45(at);
    phy::link_follower port(phy::c45_phy(bus, at));
    const auto link = port.poll({});
    REQUIRE(link.has_value());
    CHECK_EQ(link->mbps, 10'000u);
    CHECK(!port.trouble());
    CHECK_EQ(bus.c45p[at].an_restarts, negotiates ? 1u : 0u);
    bus.c45p[at].present = false;
    const auto down = port.poll(second(1));
    REQUIRE(down.has_value());
    CHECK(!down->up);
    bus.add_c45(at);
    (void)port.poll(second(2));
    (void)port.poll(second(3));
    CHECK(port.link().up);
  }
}

TEST_CASE("the wait for a link ends when it is up, asking ten times a second") {
  struct late_cable : jumping_clock {
    sim_mdio& bus;
    explicit late_cable(sim_mdio& b) : bus(b) {}
    void sleep_until(instant wake) {
      jumping_clock::sleep_until(wake);
      if (time >= instant{} + time::milliseconds(2'350))
        bus.set_cable(at, true);
    }
  };
  sim_mdio bus;
  bus.add_c22(at);
  bus.set_cable(at, false);
  late_cable clock(bus);
  phy::link_follower port(phy::c22_phy(bus, at));
  const auto link = port.wait_for_link(clock, seconds(5));
  REQUIRE(link.has_value());
  CHECK(link->up);
  CHECK(clock.now() == instant{} + time::milliseconds(2'400));
}

TEST_CASE("the wait for a link ends at its limit, whatever is wrong") {
  for (const int trouble : {0, 1, 2}) {
    sim_mdio bus;
    if (trouble != 1)
      bus.add_c22(at);
    bus.set_cable(at, false);
    if (trouble == 2)
      bus.fail_from = 0;
    jumping_clock clock;
    phy::link_follower port(phy::c22_phy(bus, at));
    CHECK(!port.wait_for_link(clock, seconds(5)));
    CHECK(clock.now() == second(5));
    CHECK(port.trouble() == (trouble == 0   ? std::nullopt
                             : trouble == 1 ? std::optional(phy::error::absent)
                                            : std::optional(phy::error::bus)));
  }
}

TEST_CASE("every phy::error has a text of its own") {
  const phy::error all[] = {phy::error::bus, phy::error::absent, phy::error::reset_timeout,
                            phy::error::unsupported};
  const std::string_view unknown = phy::describe(static_cast<phy::error>(200));
  CHECK(unknown == "unknown error");
  for (const auto& one : all) {
    CHECK(phy::describe(one) != unknown);
    for (const auto& other : all)
      CHECK((&one == &other) == (std::string_view(phy::describe(one)) == phy::describe(other)));
  }
}

TEST_CASE("c45 status and restart_autoneg ask first which parts the PHY has") {
  sim_mdio bus;
  bus.add_c45(at);
  bus.c45p[at].pcs_link = false; // which only a PHY known to have a PCS can tell
  phy::c45_phy port(bus, at);
  const auto down = port.status();
  REQUIRE(down.has_value());
  CHECK(!down->up);
  phy::c45_phy other(bus, at);
  CHECK(other.restart_autoneg().has_value());
  CHECK_EQ(bus.c45p[at].an_restarts, 1u);
  phy::c45_phy nobody(bus, at + 1);
  const auto none = nobody.status();
  REQUIRE(!none.has_value());
  CHECK(none.error() == phy::error::absent);
}

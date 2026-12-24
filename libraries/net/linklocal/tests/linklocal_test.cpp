// The link-local state machine (engine.hpp) driven directly with time passed in, and its
// driver (agent.hpp) over the simulator's clock and executor with a scripted host: the
// address sequence, RFC 3927 2.2 to 2.4's timing, conflicts, the rate limit, the loss of a
// bound address and stopping.
#include <cstdint>
#include <vector>

#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/linklocal/agent.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/linklocal/engine.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using linklocal::action;
using linklocal::state;

namespace {

constexpr io::mac_address mac_a{{0x02, 0x00, 0x00, 0x00, 0x00, 0x0a}};
constexpr io::mac_address mac_b{{0x02, 0x00, 0x00, 0x00, 0x00, 0x0b}};

linklocal::engine_config config_for(io::mac_address mac, std::uint64_t seed = 1) {
  return {.seed = random::key{seed, seed + 1}, .mac = mac};
}

bool in_range(io::ipv4_address a) {
  return a >= linklocal::first_address && a <= linklocal::last_address;
}

time::instant at_s(double s) { return time::instant{} + time::microseconds(std::int64_t(s * 1e6)); }

// Steps `e` from `now` with no conflict until it acts; returns that action.
action next_act(linklocal::engine& e, time::instant& now, bool conflict = false) {
  for (int i = 0; i < 1000; ++i) {
    const action a = e.step(now, conflict);
    if (a.what != action::kind::none)
      return a;
    if (a.next == time::instant::max())
      return a;
    now = a.next;
  }
  return {};
}

// Runs a fresh engine through a whole claim with no conflict; returns its probe times (at
// most 10: a series that does not end stops there).
std::vector<time::instant> claim(linklocal::engine& e, time::instant& now) {
  std::vector<time::instant> probes;
  e.start(now);
  while (probes.size() < 10) {
    const action a = next_act(e, now);
    if (a.what == action::kind::probe)
      probes.push_back(now);
    else
      break;
  }
  return probes;
}

} // namespace

TEST_CASE("linklocal: the first candidate is the MAC's, the same each time and in range") {
  const io::ipv4_address a = linklocal::first_candidate(mac_a);
  CHECK(in_range(a));
  CHECK(a == linklocal::first_candidate(mac_a));
  CHECK(a != linklocal::first_candidate(mac_b));
  // The seed does not change it: a host takes the same address at every start.
  CHECK(linklocal::engine(config_for(mac_a, 1)).address() ==
        linklocal::engine(config_for(mac_a, 99)).address());
}

TEST_CASE("linklocal: 169.254/16 is link-local and its reserved ends are out of range") {
  CHECK(linklocal::is_link_local(io::ipv4_address::from_octets(169, 254, 0, 1)));
  CHECK(linklocal::is_link_local(io::ipv4_address::from_octets(169, 254, 255, 255)));
  CHECK(!linklocal::is_link_local(io::ipv4_address::from_octets(169, 253, 1, 1)));
  CHECK(!linklocal::is_link_local(io::ipv4_address::from_octets(169, 255, 1, 1)));
  CHECK(linklocal::first_address == io::ipv4_address::from_octets(169, 254, 1, 0));
  CHECK(linklocal::last_address == io::ipv4_address::from_octets(169, 254, 254, 255));
  CHECK_EQ(linklocal::address_count, 254u * 256u);
}

TEST_CASE("linklocal: probes follow PROBE_WAIT, PROBE_NUM and PROBE_MIN to PROBE_MAX, then "
          "ANNOUNCE_WAIT before the bind (RFC 3927 2.2.1)") {
  time::duration shortest = time::seconds(9);
  time::duration longest{};
  for (std::uint64_t seed = 1; seed <= 20; ++seed) {
    linklocal::engine e(config_for(mac_a, seed));
    time::instant now = at_s(100);
    e.start(now);
    CHECK(e.current() == state::waiting);
    std::vector<time::instant> probes;
    action a{};
    for (;;) {
      a = next_act(e, now);
      if (a.what != action::kind::probe)
        break;
      probes.push_back(now);
      CHECK(a.address == linklocal::first_candidate(mac_a));
    }
    REQUIRE(probes.size() == 3);
    CHECK(probes[0] >= at_s(100));
    CHECK(probes[0] <= at_s(101));
    for (std::size_t i = 1; i < probes.size(); ++i) {
      const time::duration gap = probes[i] - probes[i - 1];
      CHECK(gap >= time::seconds(1));
      CHECK(gap <= time::seconds(2));
      shortest = gap < shortest ? gap : shortest;
      longest = gap > longest ? gap : longest;
    }
    CHECK(a.what == action::kind::bind);
    CHECK(a.address == linklocal::first_candidate(mac_a));
    CHECK(now - probes[2] == time::seconds(2));
    CHECK(e.current() == state::bound);
    CHECK_EQ(e.stats().probes, 3u);
    CHECK_EQ(e.stats().claimed, 1u);
    CHECK_EQ(e.stats().conflicts, 0u);
  }
  // The spacing is random over the whole interval.
  CHECK(shortest < time::milliseconds(1300));
  CHECK(longest > time::milliseconds(1700));
}

TEST_CASE("linklocal: the first probe's delay is random within PROBE_WAIT") {
  bool early = false;
  bool late = false;
  for (std::uint64_t seed = 1; seed <= 40; ++seed) {
    linklocal::engine e(config_for(mac_a, seed));
    time::instant now = at_s(0);
    e.start(now);
    (void)next_act(e, now);
    early |= now < at_s(0.5);
    late |= now > at_s(0.5);
  }
  CHECK(early);
  CHECK(late);
}

TEST_CASE("linklocal: a conflict while probing takes the next candidate after PROBE_WAIT") {
  linklocal::engine e(config_for(mac_a));
  time::instant now = at_s(0);
  e.start(now);
  action a = next_act(e, now);
  REQUIRE(a.what == action::kind::probe);
  const io::ipv4_address first = a.address;
  a = e.step(now, true);
  CHECK(a.what == action::kind::retry);
  CHECK(a.address != first);
  CHECK(in_range(a.address));
  CHECK(e.current() == state::waiting);
  CHECK(a.next >= now);
  CHECK(a.next <= now + time::seconds(1));
  CHECK_EQ(e.stats().conflicts, 1u);
  // The new candidate gets a whole series of its own.
  std::vector<time::instant> probes;
  for (;;) {
    a = next_act(e, now);
    if (a.what != action::kind::probe)
      break;
    probes.push_back(now);
  }
  CHECK_EQ(probes.size(), 3u);
  CHECK(a.what == action::kind::bind);
  // The wait before the new candidate's first probe is random, not zero.
  bool waited = false;
  for (std::uint64_t seed = 1; seed <= 20; ++seed) {
    linklocal::engine other(config_for(mac_a, seed));
    time::instant at = at_s(0);
    other.start(at);
    REQUIRE(next_act(other, at).what == action::kind::probe);
    waited |= other.step(at, true).next > at + time::milliseconds(200);
  }
  CHECK(waited);
}

TEST_CASE("linklocal: a conflict during ANNOUNCE_WAIT gives the address up before the bind") {
  linklocal::engine e(config_for(mac_a));
  time::instant now = at_s(0);
  e.start(now);
  for (int i = 0; i < 3; ++i)
    REQUIRE(next_act(e, now).what == action::kind::probe);
  CHECK(e.current() == state::claiming);
  const io::ipv4_address first = e.address();
  const action a = e.step(now + time::seconds(1), true);
  CHECK(a.what == action::kind::retry);
  CHECK(e.address() != first);
  CHECK_EQ(e.stats().claimed, 0u);
}

TEST_CASE("linklocal: a conflict outside a series is not one") {
  linklocal::engine e(config_for(mac_a));
  time::instant now = at_s(0);
  e.start(now);
  // Waiting for the first probe: the verdict of an older series is not this one's.
  CHECK(e.step(now, true).what != action::kind::retry);
  (void)claim(e, now);
  CHECK(e.current() == state::bound);
  CHECK(e.step(now + time::seconds(5), true).what == action::kind::none);
  CHECK_EQ(e.stats().conflicts, 0u);
}

TEST_CASE("linklocal: from MAX_CONFLICTS on, a new candidate waits RATE_LIMIT_INTERVAL") {
  linklocal::engine e(config_for(mac_a));
  time::instant now = at_s(0);
  e.start(now);
  for (unsigned i = 1; i <= 10; ++i) {
    REQUIRE(next_act(e, now).what == action::kind::probe);
    const action a = e.step(now, true);
    REQUIRE(a.what == action::kind::retry);
    if (i < 10) {
      CHECK(a.next <= now + time::seconds(1));
    } else {
      CHECK(a.next == now + time::seconds(60));
    }
  }
  CHECK_EQ(e.stats().conflicts, 10u);
  CHECK_EQ(e.stats().rate_limited, 1u);
  // Nothing happens before the interval ends.
  CHECK(e.step(now + time::seconds(59), false).what == action::kind::none);
  CHECK(e.step(now + time::seconds(60), false).what == action::kind::probe);
}

TEST_CASE("linklocal: the conflicts before an address that was held for RATE_LIMIT_INTERVAL no "
          "longer count; those before one lost sooner do") {
  for (const bool held_long : {true, false}) {
    linklocal::engine e(config_for(mac_a));
    time::instant now = at_s(0);
    e.start(now);
    for (int i = 0; i < 9; ++i) {
      REQUIRE(next_act(e, now).what == action::kind::probe);
      REQUIRE(e.step(now, true).what == action::kind::retry);
    }
    while (e.current() != state::bound)
      (void)next_act(e, now);
    now = now + (held_long ? time::seconds(60) : time::milliseconds(59'999));
    e.lost(now);
    CHECK_EQ(e.stats().conflicts, 10u);
    CHECK_EQ(e.stats().rate_limited, held_long ? 0u : 1u);
    const time::instant next = e.step(now, false).next;
    CHECK(held_long ? next <= now + time::seconds(1) : next == now + time::seconds(60));
  }
}

TEST_CASE("linklocal: a series another prober took starts again for the same candidate, later") {
  linklocal::engine e(config_for(mac_a));
  time::instant now = at_s(0);
  e.start(now);
  REQUIRE(next_act(e, now).what == action::kind::probe);
  REQUIRE(next_act(e, now).what == action::kind::probe); // two probes sent
  const io::ipv4_address first = e.address();
  const action a = e.interrupted(now);
  CHECK(a.what == action::kind::none);
  CHECK(a.address == first);
  CHECK(e.current() == state::waiting);
  CHECK(a.next == now + time::seconds(2)); // PROBE_MAX, longer than PROBE_WAIT
  CHECK_EQ(e.stats().interrupted, 1u);
  CHECK_EQ(e.stats().conflicts, 0u); // not a conflict: the candidate is kept
  // Nothing before then; then a whole series of three for the same address.
  CHECK(e.step(now + time::milliseconds(1999), false).what == action::kind::none);
  now = a.next;
  std::vector<time::instant> probes;
  action next{};
  for (;;) {
    next = next_act(e, now);
    if (next.what != action::kind::probe)
      break;
    CHECK(next.address == first);
    probes.push_back(now);
  }
  CHECK_EQ(probes.size(), 3u);
  CHECK(next.what == action::kind::bind);
  CHECK(next.address == first);
}

TEST_CASE("linklocal: a taken series waits out the rate limit and does nothing once bound") {
  linklocal::engine e(config_for(mac_a));
  time::instant now = at_s(0);
  e.start(now);
  for (unsigned i = 1; i <= 10; ++i) {
    REQUIRE(next_act(e, now).what == action::kind::probe);
    REQUIRE(e.step(now, true).what == action::kind::retry);
  }
  // Waiting RATE_LIMIT_INTERVAL: an interruption does not bring the next probe forward.
  CHECK(e.interrupted(now).next == now + time::seconds(60));
  // Bound: nothing to interrupt.
  linklocal::engine b(config_for(mac_b));
  time::instant at = at_s(0);
  (void)claim(b, at);
  REQUIRE(b.current() == state::bound);
  CHECK(b.interrupted(at).next == time::instant::max());
  CHECK(b.current() == state::bound);
  CHECK_EQ(b.stats().interrupted, 0u);
}

TEST_CASE("linklocal: candidates after a conflict stay in range and differ between hosts") {
  linklocal::timing t{};
  t.max_conflicts = 1'000'000;
  linklocal::engine_config ca = config_for(mac_a, 5);
  ca.times = t;
  linklocal::engine_config cb = config_for(mac_a, 6); // the same MAC, another seed
  cb.times = t;
  linklocal::engine_config cc = config_for(mac_b, 5); // another MAC, the same seed
  cc.times = t;
  linklocal::engine ea(ca);
  linklocal::engine eb(cb);
  linklocal::engine ec(cc);
  time::instant na = at_s(0);
  time::instant nb = at_s(0);
  time::instant nc = at_s(0);
  ea.start(na);
  eb.start(nb);
  ec.start(nc);
  unsigned same_mac = 0;
  unsigned same_seed = 0;
  io::ipv4_address low = linklocal::last_address;
  io::ipv4_address high = linklocal::first_address;
  for (int i = 0; i < 2000; ++i) {
    REQUIRE(next_act(ea, na).what == action::kind::probe);
    REQUIRE(next_act(eb, nb).what == action::kind::probe);
    REQUIRE(next_act(ec, nc).what == action::kind::probe);
    const action a = ea.step(na, true);
    const action b = eb.step(nb, true);
    const action c = ec.step(nc, true);
    CHECK(in_range(a.address));
    low = a.address < low ? a.address : low;
    high = a.address > high ? a.address : high;
    same_mac += a.address == b.address ? 1 : 0;
    same_seed += a.address == c.address ? 1 : 0;
  }
  CHECK(same_mac < 3);
  CHECK(same_seed < 3);
  // Spread over the range: the extremes of 2,000 draws are near its ends.
  CHECK(low < io::ipv4_address::from_octets(169, 254, 3, 0));
  CHECK(high > io::ipv4_address::from_octets(169, 254, 252, 0));
}

TEST_CASE("linklocal: a bound address lost to another host is replaced") {
  linklocal::engine e(config_for(mac_a));
  time::instant now = at_s(0);
  (void)claim(e, now);
  const io::ipv4_address first = e.address();
  e.lost(now);
  CHECK(e.current() == state::waiting);
  CHECK(e.address() != first);
  CHECK_EQ(e.stats().conflicts, 1u);
  const std::vector<time::instant> probes = claim(e, now);
  CHECK_EQ(probes.size(), 3u);
  CHECK(e.current() == state::bound);
  CHECK_EQ(e.stats().claimed, 2u);
  // lost() while not bound does nothing.
  linklocal::engine idle(config_for(mac_a));
  idle.lost(now);
  CHECK(idle.current() == state::idle);
  CHECK_EQ(idle.stats().conflicts, 0u);
}

TEST_CASE("linklocal: stop reports a bound address and a restart probes the same one first") {
  linklocal::engine e(config_for(mac_a));
  time::instant now = at_s(0);
  CHECK(!e.stop());
  (void)claim(e, now);
  const io::ipv4_address held = e.address();
  CHECK(e.stop());
  CHECK(e.current() == state::idle);
  CHECK(e.step(now + time::seconds(10), false).what == action::kind::none);
  e.start(now);
  CHECK(e.current() == state::waiting);
  const action a = next_act(e, now);
  CHECK(a.what == action::kind::probe);
  CHECK(a.address == held);
  CHECK(!e.stop()); // probing, not bound
  // Stopped, it sends nothing however late it is stepped.
  CHECK(e.step(now + time::seconds(10), false).what == action::kind::none);
  // Stopped after one probe, a restart sends a whole series again.
  CHECK_EQ(claim(e, now).size(), 3u);
  CHECK(e.current() == state::bound);
  CHECK(e.stop());
  // start() while running does nothing.
  e.start(now);
  const time::instant first_wait = e.step(now, false).next;
  e.start(now + time::seconds(30));
  CHECK(e.step(now, false).next == first_wait);
}

TEST_CASE("linklocal: a config valid() refuses is refused by the constructor") {
  linklocal::engine_config c = config_for(mac_a);
  CHECK(c.valid());
  c.times.probe_num = 0;
  CHECK(!c.valid());
  c = config_for(mac_a);
  c.times.probe_min = time::seconds(3);
  CHECK(!c.valid());
  c = config_for(mac_a);
  c.times.probe_min = time::duration{};
  CHECK(!c.valid());
  c = config_for(mac_a);
  c.times.probe_wait = time::seconds(-1);
  CHECK(!c.valid());
  c = config_for(mac_a);
  c.times.announce_wait = time::seconds(-1);
  CHECK(!c.valid());
  c = config_for(mac_a);
  c.times.rate_limit_interval = time::seconds(-1);
  CHECK(!c.valid());

  c.times.probe_num = 0;
  using make_fn = void (*)(const linklocal::engine_config&);
  volatile make_fn make = [](const linklocal::engine_config& bad) { (void)linklocal::engine(bad); };
  io::testing::thrown caught = io::testing::thrown::none;
  try {
    make(c);
  } catch (const vtr::invalid_argument& e) {
    caught = io::testing::kind_of(e);
    CHECK(e.code() == vtr::errc::invalid_argument);
  }
  CHECK(caught == io::testing::thrown::invalid_argument);
}

// ---- ARP from a link-local address ----

namespace {
// An ARP reply as the stack sends it (60 octets, zero padded), from `sender` to b's MAC.
std::vector<std::byte> arp_frame(io::ipv4_address sender, std::uint8_t op = 2) {
  std::vector<std::byte> f(60, std::byte{0});
  const std::uint8_t head[] = {0x02, 0, 0,    0, 0, 0x0b, 0x02, 0,  0,    0, 0, 0x0a, 0x08, 0x06,
                               0x00, 1, 0x08, 0, 6, 4,    0,    op, 0x02, 0, 0, 0,    0,    0x0a};
  for (std::size_t i = 0; i < sizeof head; ++i)
    f[i] = std::byte{head[i]};
  for (int i = 0; i < 4; ++i)
    f[28 + static_cast<std::size_t>(i)] = std::byte{sender.octet(i)};
  return f;
}
bool to_broadcast(const std::vector<std::byte>& f) {
  for (std::size_t i = 0; i < 6; ++i)
    if (f[i] != std::byte{0xff})
      return false;
  return true;
}
} // namespace

TEST_CASE("linklocal: an ARP packet from a link-local address goes as broadcast (RFC 3927 2.5)") {
  const io::ipv4_address ll = io::ipv4_address::from_octets(169, 254, 7, 9);
  std::vector<std::byte> reply = arp_frame(ll);
  linklocal::broadcast_link_local_arp(reply);
  CHECK(to_broadcast(reply));
  CHECK(reply[6] == std::byte{0x02}); // only the destination changes
  CHECK(reply[11] == std::byte{0x0a});
  CHECK(reply[21] == std::byte{2});
  std::vector<std::byte> request = arp_frame(ll, 1); // a unicast request, as a refresh
  linklocal::broadcast_link_local_arp(request);
  CHECK(to_broadcast(request));
  // Exactly the 32 octets an ARP packet needs are enough.
  std::vector<std::byte> shortest = arp_frame(ll);
  shortest.resize(32);
  linklocal::broadcast_link_local_arp(shortest);
  CHECK(to_broadcast(shortest));
}

TEST_CASE("linklocal: other frames are left as they are") {
  const io::ipv4_address ll = io::ipv4_address::from_octets(169, 254, 7, 9);
  const auto unchanged = [](std::vector<std::byte> f) {
    const std::vector<std::byte> before = f;
    linklocal::broadcast_link_local_arp(f);
    return f == before;
  };
  CHECK(unchanged(arp_frame(io::ipv4_address::from_octets(10, 0, 0, 2))));
  CHECK(unchanged(arp_frame(io::ipv4_address::from_octets(169, 253, 7, 9))));
  CHECK(unchanged(arp_frame(io::ipv4_address::from_octets(168, 254, 7, 9))));
  std::vector<std::byte> f = arp_frame(ll);
  f.resize(31); // too short for the sender address
  CHECK(unchanged(f));
  // Not ARP: each identifying octet changed in turn.
  for (const std::size_t at : {12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u}) {
    std::vector<std::byte> g = arp_frame(ll);
    g[at] = std::byte{static_cast<unsigned char>(std::to_integer<unsigned>(g[at]) ^ 0x40)};
    CHECK(unchanged(g));
  }
}

// ---- the driver ----

namespace {

// A host that records what the agent asks and reports a conflict for the addresses in
// `taken`.
struct scripted_host {
  std::vector<io::ipv4_address> probes;
  std::vector<io::ipv4_address> binds;
  std::vector<io::ipv4_address> taken;
  io::ipv4_address probing{};
  io::ipv4_address bound{};
  unsigned ends = 0;
  unsigned unbinds = 0;

  void probe(io::ipv4_address a) {
    probes.push_back(a);
    probing = a;
  }
  [[nodiscard]] bool conflict() const {
    for (const io::ipv4_address t : taken)
      if (t == probing)
        return true;
    return false;
  }
  void probe_done() {
    probing = {};
    ++ends;
  }
  void bind(io::ipv4_address a) {
    binds.push_back(a);
    bound = a;
  }
  void unbind() {
    bound = {};
    ++unbinds;
  }
};

struct fixture {
  fixture() : world(3), vc(world), ex(time::clock_ref(vc)) {}
  sim::world world;
  sim::virtual_clock vc;
  exec::executor ex;
  scripted_host host;
  io::cancel_source stop;

  // Runs the executor until `limit` of simulated time has passed.
  void run_for(time::duration limit) {
    const time::instant end = world.now() + limit;
    for (;;) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      if (progress)
        continue;
      const time::instant d = ex.next_timer();
      if (d > end)
        break;
      world.wait(d);
    }
    if (world.now() < end)
      world.wait(end);
  }
};

using agent_t = linklocal::agent<exec::executor, scripted_host>;

} // namespace

TEST_CASE("linklocal-agent: claims the first candidate with three probes and binds it") {
  fixture f;
  agent_t ag(f.ex, f.host, config_for(mac_a));
  f.ex.spawn(ag.run(f.stop.token()));
  f.run_for(time::seconds(3));
  CHECK(f.host.binds.empty()); // 3 probes and ANNOUNCE_WAIT take more than 4 s
  f.run_for(time::seconds(7));
  REQUIRE(f.host.binds.size() == 1);
  CHECK(f.host.binds[0] == linklocal::first_candidate(mac_a));
  CHECK_EQ(f.host.probes.size(), 3u);
  CHECK_EQ(f.host.ends, 1u); // the series ended before the bind
  CHECK(ag.state().current() == state::bound);
  f.stop.request_cancel();
  f.run_for(time::seconds(1));
  CHECK_EQ(f.host.unbinds, 1u);
  CHECK(f.ex.stats().live_tasks == 0);
}

TEST_CASE("linklocal-agent: a taken candidate is passed over") {
  fixture f;
  f.host.taken.push_back(linklocal::first_candidate(mac_a));
  agent_t ag(f.ex, f.host, config_for(mac_a));
  f.ex.spawn(ag.run(f.stop.token()));
  f.run_for(time::seconds(20));
  REQUIRE(f.host.binds.size() == 1);
  CHECK(f.host.binds[0] != linklocal::first_candidate(mac_a));
  CHECK(in_range(f.host.binds[0]));
  CHECK_EQ(ag.state().stats().conflicts, 1u);
  CHECK(f.host.probes.front() == linklocal::first_candidate(mac_a));
  CHECK_EQ(f.host.ends, 2u); // the conflicting series, then the claimed one
  f.stop.request_cancel();
  f.run_for(time::seconds(1));
}

TEST_CASE("linklocal-agent: lost() claims another address") {
  fixture f;
  agent_t ag(f.ex, f.host, config_for(mac_a));
  f.ex.spawn(ag.run(f.stop.token()));
  f.run_for(time::seconds(10));
  REQUIRE(f.host.binds.size() == 1);
  // The stack unconfigures a lost address itself; the agent only claims another.
  f.host.taken.push_back(f.host.binds[0]);
  ag.lost();
  f.run_for(time::seconds(10));
  REQUIRE(f.host.binds.size() == 2);
  CHECK(f.host.binds[1] != f.host.binds[0]);
  CHECK_EQ(f.host.unbinds, 0u);
  f.stop.request_cancel();
  f.run_for(time::seconds(1));
}

TEST_CASE("linklocal-agent: lost() with nothing bound is ignored") {
  fixture f;
  agent_t ag(f.ex, f.host, config_for(mac_a));
  f.ex.spawn(ag.run(f.stop.token()));
  f.run_for(time::milliseconds(1500));
  ag.lost();
  f.run_for(time::seconds(10));
  REQUIRE(f.host.binds.size() == 1);
  CHECK(f.host.binds[0] == linklocal::first_candidate(mac_a));
  CHECK_EQ(ag.state().stats().conflicts, 0u);
  f.stop.request_cancel();
  f.run_for(time::seconds(1));
}

TEST_CASE("linklocal-agent: stopped while probing it ends the series and binds nothing") {
  fixture f;
  agent_t ag(f.ex, f.host, config_for(mac_a));
  f.ex.spawn(ag.run(f.stop.token()));
  f.run_for(time::seconds(2));
  CHECK(!f.host.probes.empty());
  f.stop.request_cancel();
  f.run_for(time::seconds(10));
  CHECK(f.host.binds.empty());
  CHECK_EQ(f.host.unbinds, 0u);
  CHECK_EQ(f.host.ends, 1u);
  CHECK(f.host.probing.is_any());
  CHECK(f.ex.stats().live_tasks == 0);
}

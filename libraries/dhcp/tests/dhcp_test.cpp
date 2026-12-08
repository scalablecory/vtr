// DHCP client against a scripted server, both on the native stack over a simulated
// segment.
#include "sim_network.hpp"

#include <vtr/dhcp/dhcp.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/testing/testing.hpp>

#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::sim_network;

namespace {
struct server_script {
  unsigned ignore_discovers = 0; // silence for the first N discovers
  unsigned nak_requests = 0;     // NAK the first N requests
  bool stop_after_bind = false;  // go silent once a lease was acknowledged
  std::uint32_t lease_seconds = 120;
  std::uint8_t next_host = 50;
  bool nak_reboot = false;      // NAK INIT-REBOOT requests (the client moved networks)
  unsigned nak_renewals = 0;    // NAK the first N renewal (or rebinding) requests
  std::uint32_t t1 = 0, t2 = 0; // sent as options 58 and 59 if nonzero
  unsigned broadcast_flags = 0; // client messages with the BROADCAST bit set
  unsigned discovers = 0, requests = 0, declines = 0, renewals = 0, reboots = 0, releases = 0;
  io::ipv4_address released{};
  bool bound = false;
};

std::size_t reply(std::span<std::byte> out, const dhcp::message& req, dhcp::message_type type,
                  io::ipv4_address yi, std::uint32_t lease, std::uint32_t t1 = 0,
                  std::uint32_t t2 = 0) {
  std::memset(out.data(), 0, 300);
  out[0] = std::byte{2};
  out[1] = std::byte{1};
  out[2] = std::byte{6};
  store_be32(out.data() + 4, req.xid);
  store_be16(out.data() + 10, req.flags);
  store_be32(out.data() + 16, yi.value);
  std::memcpy(out.data() + 28, req.chaddr.bytes.data(), 6);
  store_be32(out.data() + 236, dhcp::magic_cookie);
  std::size_t i = 240;
  auto opt = [&](std::uint8_t code, std::uint32_t v, std::size_t len) {
    out[i++] = std::byte{code};
    out[i++] = std::byte(static_cast<std::uint8_t>(len));
    if (len == 1)
      out[i] = std::byte(static_cast<std::uint8_t>(v));
    else
      store_be32(out.data() + i, v);
    i += len;
  };
  opt(53, static_cast<std::uint32_t>(type), 1);
  opt(54, addr(1).value, 4);
  if (type != dhcp::message_type::nak) {
    opt(51, lease, 4);
    opt(1, 0xffffff00u, 4);
    opt(3, addr(1).value, 4);
    if (t1 != 0)
      opt(58, t1, 4);
    if (t2 != 0)
      opt(59, t2, 4);
  }
  out[i++] = std::byte{255};
  return 300;
}

task<void> server(net::stack& st, server_script& sc, io::cancel_token stop) {
  auto sock = st.udp_bind(dhcp::server_port);
  VTR_ASSERT(sock.has_value());
  fixed_buffer_pool<2048, 8> pool;
  io::ipv4_address offered{};
  while (!stop.requested()) {
    auto c = co_await sock->receive_from(pool.try_acquire(), stop);
    if (!c.status)
      co_return;
    auto m = dhcp::parse(c.buffer.bytes());
    if (!m || m->op != 1 || !m->type)
      continue;
    sc.broadcast_flags += (m->flags & 0x8000) != 0;
    if (sc.stop_after_bind && sc.bound)
      continue;
    lease out = pool.try_acquire();
    std::size_t n = 0;
    io::ipv4_endpoint to{io::ipv4_address::broadcast(), dhcp::client_port};
    switch (*m->type) {
    case dhcp::message_type::discover:
      if (++sc.discovers <= sc.ignore_discovers)
        continue;
      offered = addr(sc.next_host);
      n = reply(out.spare(), *m, dhcp::message_type::offer, offered, sc.lease_seconds, sc.t1,
                sc.t2);
      break;
    case dhcp::message_type::request:
      ++sc.requests;
      if (m->ciaddr.is_any() && m->requested && !m->server_id) { // INIT-REBOOT
        ++sc.reboots;
        if (sc.nak_reboot) {
          n = reply(out.spare(), *m, dhcp::message_type::nak, {}, 0);
          break;
        }
        n = reply(out.spare(), *m, dhcp::message_type::ack, *m->requested, sc.lease_seconds, sc.t1,
                  sc.t2);
        sc.bound = true;
        break;
      }
      if (!m->ciaddr.is_any()) {
        ++sc.renewals;
        to = {m->ciaddr, dhcp::client_port};
        if (sc.nak_renewals > 0) {
          --sc.nak_renewals;
          n = reply(out.spare(), *m, dhcp::message_type::nak, {}, 0);
          break;
        }
        n = reply(out.spare(), *m, dhcp::message_type::ack, m->ciaddr, sc.lease_seconds, sc.t1,
                  sc.t2);
        break;
      }
      if (sc.nak_requests > 0) {
        --sc.nak_requests;
        n = reply(out.spare(), *m, dhcp::message_type::nak, {}, 0);
        break;
      }
      n = reply(out.spare(), *m, dhcp::message_type::ack, m->requested.value_or(offered),
                sc.lease_seconds, sc.t1, sc.t2);
      sc.bound = true;
      break;
    case dhcp::message_type::release:
      ++sc.releases;
      sc.released = m->ciaddr;
      continue;
    case dhcp::message_type::decline:
      ++sc.declines;
      ++sc.next_host;
      continue;
    default:
      continue;
    }
    out.commit(static_cast<std::uint32_t>(n));
    (void)co_await sock->send_to(std::move(out), to);
  }
}

struct setup {
  explicit setup(std::uint64_t seed = 1) : n(seed) {
    n.add_host(1);        // server, 10.0.0.1
    n.add_host(2, false); // client, unconfigured
  }
  sim_network n;
  server_script script;
  io::cancel_source stop;        // the server
  io::cancel_source client_stop; // the client, stopped first so its RELEASE is seen
  bool release_on_stop = true;
  unsigned max_conflicts = 10;
  frame_resource* frames = nullptr; // the client's coroutine frames
  duration initial_delay_max{};
  fixed_buffer_pool<2048, 8> pool;
  ip::interface_config seen{}; // the interface when the scenario's condition held
  instant started_at{}, done_at{};

  template <class Store = dhcp::no_lease_store>
  using client_t = dhcp::client<net::udp_socket, exec::executor, net::dhcp_host_adapter, Store>;
  using client_type = client_t<>;

  template <class C>
  task<void> run_client(C& c) {
    co_await c.run(client_stop.token());
  }
};

// Lease storage backed by a test-owned slot (a file in the TAP composition).
struct memory_store {
  std::optional<dhcp::stored_lease>* slot;
  std::optional<dhcp::stored_lease> load() noexcept { return *slot; }
  void save(const dhcp::stored_lease& l) noexcept { *slot = l; }
  void clear() noexcept { slot->reset(); }
};
} // namespace

namespace {
template <class Store = dhcp::no_lease_store>
task<void>
scenario(setup& s, std::type_identity_t<std::function<bool(setup&, setup::client_t<Store>&)>> until,
         duration limit, bool* ok, Store store = {}) {
  auto& client_stack = s.n.hosts[1]->net;
  auto sock = client_stack.udp_bind(dhcp::client_port);
  VTR_ASSERT(sock.has_value());
  net::dhcp_host_adapter host(client_stack);
  dhcp::config cfg{.seed = random::key{0x6468, 0x6370}};
  cfg.hostname = "vtr";
  cfg.release_on_stop = s.release_on_stop;
  cfg.max_conflicts = s.max_conflicts;
  cfg.frames = s.frames;
  cfg.initial_delay_max = s.initial_delay_max;
  setup::client_t<Store> c(*sock, s.n.ex, host, client_stack.mac(), s.pool, cfg, store);
  net::report_address_loss(client_stack, c);
  s.n.ex.spawn(server(s.n.hosts[0]->net, s.script, s.stop.token()));
  s.n.ex.spawn(s.run_client(c));
  s.started_at = s.n.ex.now();
  const instant end = s.n.ex.now() + limit;
  while (s.n.ex.now() < end && !until(s, c))
    co_await s.n.ex.sleep_for(milliseconds(10));
  *ok = until(s, c);
  s.seen = client_stack.interface();
  s.done_at = s.n.ex.now();
  s.client_stop.request_cancel();
  co_await s.n.ex.sleep_for(milliseconds(200));
  s.stop.request_cancel();
  co_await s.n.ex.sleep_for(milliseconds(1));
}
} // namespace

TEST_CASE("dhcp: binds, configures the stack and renews at T1") {
  // The client's frames come from config::frames: all of them, none left behind.
  frame_pool_set<fixed_frame_pool<512, 8>, fixed_frame_pool<2048, 8>, fixed_frame_pool<16384, 2>>
      frames; // the large class for Clang -O2, which merges callee frames (HALO)
  setup s;
  s.frames = &frames;
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s,
      [](setup& st, setup::client_type& c) {
        return c.current() == dhcp::state::bound && st.script.renewals >= 2;
      },
      seconds(400), &ok)));
  CHECK(ok);
  auto& ifc = s.seen;
  CHECK(ifc.address == addr(50));
  CHECK_EQ(ifc.prefix_length, 24);
  CHECK(ifc.gateway == addr(1));
  CHECK(frames.allocations() > 0);
  CHECK_EQ(frames.fallbacks(), 0u);
  CHECK_EQ(frames.in_use(), 0u);
}

TEST_CASE("dhcp: initial_delay_max delays the first DISCOVER by a random time (RFC 2131 4.4.1)") {
  auto first_discover = [](duration max) {
    setup s;
    s.initial_delay_max = max;
    bool ok = false;
    VTR_ASSERT(s.n.run(scenario(
        s, [](setup&, setup::client_type& c) { return c.stats().discovers >= 1; }, seconds(20),
        &ok)));
    VTR_ASSERT(ok);
    return s.done_at - s.started_at;
  };
  // Default zero: the DISCOVER goes at once (the boot-to-ready target).
  CHECK(first_discover(duration::zero()) <= milliseconds(10));
  // With 10 s: a random wait, more than none and at most the maximum. (This seed draws
  // more than 500 ms, which the next case relies on.)
  const duration d = first_discover(seconds(10));
  CHECK(d > milliseconds(500));
  CHECK(d <= seconds(10) + milliseconds(10));
}

TEST_CASE("dhcp: a stop during the initial delay sends nothing") {
  setup s;
  s.initial_delay_max = seconds(10);
  bool ok = false;
  // The condition never holds before the 1 s limit: the scenario stops the client while
  // it waits (the drawn delay is above 1 s for this seed, checked by the case above).
  REQUIRE(s.n.run(scenario(
      s, [](setup&, setup::client_type& c) { return c.stats().discovers >= 1; }, milliseconds(500),
      &ok)));
  CHECK(!ok);
  CHECK_EQ(s.script.discovers, 0u);
}

TEST_CASE("dhcp: retries with backoff through server silence, and survives a NAK") {
  setup s;
  s.script.ignore_discovers = 3;
  s.script.nak_requests = 1;
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup&, setup::client_type& c) { return c.current() == dhcp::state::bound; },
      seconds(300), &ok)));
  CHECK(ok);
  CHECK(s.script.discovers >= 5u); // 3 ignored, 1 answered then NAKed, 1 more
  CHECK(s.done_at >
        instant{seconds(4 + 8 + 16 - 3).ns}); // exponential backoff (with +/-1 s jitter)
}

TEST_CASE("dhcp: declines a conflicting address and takes the next offer") {
  setup s;
  s.n.add_host(50); // already using 10.0.0.50
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup&, setup::client_type& c) { return c.current() == dhcp::state::bound; },
      seconds(120), &ok)));
  CHECK(ok);
  CHECK_EQ(s.script.declines, 1u);
  CHECK(s.seen.address == addr(51));
}

TEST_CASE("dhcp: an address lost to another host is given up and replaced (RFC 5227 2.4)") {
  setup s;
  bool ok = false;
  bool squatter = false;
  instant bound_at = instant::max();
  REQUIRE(s.n.run(scenario(
      s,
      [&squatter, &bound_at](setup& st, setup::client_type& c) {
        if (bound_at == instant::max() && c.current() == dhcp::state::bound)
          bound_at = st.n.ex.now();
        // Once our announcements are done, a host that skipped probing configures our
        // address and announces it: we defend once; its defense is the second conflict
        // within DEFEND_INTERVAL, and we give the address up.
        if (!squatter && st.n.ex.now() >= bound_at + seconds(5)) {
          squatter = true;
          st.n.add_host(50, false).net.configure({addr(50), 24, {}});
        }
        return c.stats().addresses_lost == 1 && c.current() == dhcp::state::bound;
      },
      seconds(120), &ok)));
  CHECK(ok);
  CHECK_EQ(s.script.declines, 1u); // .50 offered again, its probe answered: declined
  CHECK(s.seen.address == addr(51));
  CHECK(s.n.hosts[1]->net.stats().address_defended >= 1u);
}

TEST_CASE("dhcp: the conflict count restarts after a successful bind") {
  // MAX_CONFLICTS 2: one conflict, a bind, the address lost, one more conflict. The second
  // conflict is the first since the bind, so the client retries after decline_wait (10 s),
  // not after the 60 s rate limit.
  setup s;
  s.max_conflicts = 2;
  s.n.add_host(50); // the first offer conflicts
  bool ok = false, squatter = false;
  instant bound_at = instant::max(), lost_at = instant::max(), rebound_at = instant::max();
  REQUIRE(s.n.run(scenario(
      s,
      [&](setup& st, setup::client_type& c) {
        const auto now = st.n.ex.now();
        if (bound_at == instant::max() && c.current() == dhcp::state::bound)
          bound_at = now;
        if (!squatter && now >= bound_at + seconds(5)) {
          squatter = true; // takes 10.0.0.51, which the server offers again after the loss
          st.n.add_host(51, false).net.configure({addr(51), 24, {}});
        }
        if (lost_at == instant::max() && c.stats().addresses_lost == 1)
          lost_at = now;
        if (lost_at != instant::max() && rebound_at == instant::max() &&
            c.current() == dhcp::state::bound)
          rebound_at = now;
        return rebound_at != instant::max();
      },
      seconds(300), &ok)));
  REQUIRE(ok);
  CHECK_EQ(s.script.declines, 2u);
  CHECK(s.seen.address == addr(52));
  CHECK(rebound_at - lost_at < seconds(40)); // decline_wait, not rate_limit_interval
}

TEST_CASE("dhcp: an empty buffer pool paces retries instead of spinning") {
  // Every buffer is held for a minute: sends and receives fail. A receive failure used to
  // end the attempt at once, so the DISCOVER loop never suspended. Run in a child bounded
  // by an alarm, so a spin fails the test instead of hanging it.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(20);
    setup s;
    std::vector<lease> held;
    for (lease l = s.pool.try_acquire(); !l.empty(); l = s.pool.try_acquire())
      held.push_back(std::move(l));
    bool ok = false;
    std::uint64_t discovers_starved = 0, no_buffer = 0;
    const bool ran = s.n.run(scenario(
        s,
        [&](setup& st, setup::client_type& c) {
          if (!held.empty() && st.n.ex.now() >= instant{seconds(60).ns}) {
            discovers_starved = c.stats().discovers;
            no_buffer = c.stats().receive_no_buffer;
            held.clear();
          }
          return held.empty() && c.current() == dhcp::state::bound;
        },
        seconds(200), &ok));
    // Backoff 4, 8, 16, 32 s (+/- 1 s): about five attempts in the minute, each waited out.
    const bool paced = discovers_starved >= 3 && discovers_starved <= 8 && no_buffer >= 3 &&
                       no_buffer <= discovers_starved;
    ::_exit(ran && ok && paced ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the client spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

namespace {
using failing_socket = io::testing::failing_datagram_socket;

task<void> run_failing(dhcp::client<failing_socket, exec::executor, net::dhcp_host_adapter>& c,
                       io::cancel_token stop) {
  co_await c.run(stop);
}
} // namespace

TEST_CASE("dhcp: a failing socket paces retries instead of spinning") {
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(20);
    setup s;
    failing_socket sock;
    net::dhcp_host_adapter host(s.n.hosts[1]->net);
    dhcp::config cfg{.seed = random::key{1, 2}};
    dhcp::client<failing_socket, exec::executor, net::dhcp_host_adapter> c(
        sock, s.n.ex, host, s.n.hosts[1]->net.mac(), s.pool, cfg);
    io::cancel_source stop;
    s.n.ex.spawn(run_failing(c, stop.token()));
    (void)s.n.run_until([&] { return s.n.ex.now() >= instant{seconds(60).ns}; });
    const auto st = c.stats();
    stop.request_cancel();
    (void)s.n.run_until([] { return false; }, milliseconds(10));
    const bool paced = st.discovers >= 3 && st.discovers <= 8 && st.receive_errors >= 3 &&
                       st.receive_errors <= st.discovers && sock.receives == st.receive_errors;
    ::_exit(paced ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the client spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

TEST_CASE("dhcp: with the timer heap full the client counts it and still binds") {
  // Every deadline and wait fails to arm. Receives wait for the next packet instead of
  // timing out, so the client is suspended, never spinning, and the server's answers
  // still bind it; the failures are counted.
  setup s;
  auto& client_stack = s.n.hosts[1]->net;
  auto sock = client_stack.udp_bind(dhcp::client_port);
  REQUIRE(sock.has_value());
  net::dhcp_host_adapter host(client_stack);
  dhcp::config cfg{.seed = random::key{3, 4}};
  setup::client_type c(*sock, s.n.ex, host, client_stack.mac(), s.pool, cfg);
  // Full before the client starts: it never holds a slot of its own to reuse.
  io::cancel_source fill_src;
  std::vector<std::unique_ptr<exec::executor::deadline>> fill;
  for (;;) {
    auto d = std::make_unique<exec::executor::deadline>(s.n.ex, fill_src, instant::max());
    if (!d->active())
      break;
    fill.push_back(std::move(d));
  }
  s.n.ex.spawn(server(s.n.hosts[0]->net, s.script, s.stop.token()));
  s.n.ex.spawn(s.run_client(c));
  CHECK(s.n.run_until([&] { return c.current() == dhcp::state::bound; }, seconds(60)));
  CHECK(c.stats().timer_failures > 0u);
  fill.clear();
  s.client_stop.request_cancel();
  s.stop.request_cancel();
  (void)s.n.run_until([&] { return s.n.ex.stats().live_tasks == 0; }, seconds(5));
}

TEST_CASE("dhcp: T1 and T2 out of order fall back to the defaults (RFC 2131 4.4.5)") {
  setup s;
  s.script.t1 = 200; // past the 120 s lease, and after T2
  s.script.t2 = 100;
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s,
      [](setup& st, setup::client_type& c) {
        return c.current() == dhcp::state::bound && st.script.renewals >= 1;
      },
      seconds(100), &ok)));
  CHECK(ok); // renewed at the default T1 (60 s), not after the lease ran out
  CHECK_EQ(s.script.broadcast_flags, 0u); // the stack takes unicast before it has an address
}

TEST_CASE("dhcp: a NAK to a renewal drops the lease and starts over (RFC 2131 4.4.5)") {
  setup s;
  s.script.nak_renewals = 1;
  bool ok = false;
  bool lost = false;
  REQUIRE(s.n.run(scenario(
      s,
      [&lost](setup& st, setup::client_type& c) {
        lost |= c.stats().naks == 1 && !st.n.hosts[1]->net.interface().configured();
        // Bound again, with the interface configured (the scenario then stops the client).
        return lost && c.current() == dhcp::state::bound &&
               st.n.hosts[1]->net.interface().configured();
      },
      seconds(400), &ok)));
  CHECK(ok);
  CHECK_EQ(s.script.discovers, 2u); // INIT again after the NAK
}

TEST_CASE("dhcp: lease expiry after server loss unconfigures the interface") {
  setup s;
  s.script.stop_after_bind = true;
  bool ok = false;
  bool was_bound = false;
  REQUIRE(s.n.run(scenario(
      s,
      [&was_bound](setup& st, setup::client_type& c) {
        was_bound |= c.current() == dhcp::state::bound;
        return was_bound && c.stats().expirations == 1 &&
               !st.n.hosts[1]->net.interface().configured();
      },
      seconds(400), &ok)));
  CHECK(ok);
}

TEST_CASE("dhcp: an orderly stop releases the lease") {
  setup s;
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup&, setup::client_type& c) { return c.current() == dhcp::state::bound; },
      seconds(60), &ok)));
  CHECK(ok);
  CHECK_EQ(s.script.releases, 1u);
  CHECK(s.script.released == addr(50));
  CHECK(!s.n.hosts[1]->net.interface().configured());
  setup quiet;
  quiet.release_on_stop = false;
  REQUIRE(quiet.n.run(scenario(
      quiet, [](setup&, setup::client_type& c) { return c.current() == dhcp::state::bound; },
      seconds(60), &ok)));
  CHECK_EQ(quiet.script.releases, 0u);
}

TEST_CASE("dhcp: a stored lease is confirmed with INIT-REBOOT, or replaced after a NAK") {
  std::optional<dhcp::stored_lease> slot;
  bool ok = false;
  {
    setup s;
    s.release_on_stop = false; // a restart, not a release: keep the stored lease
    REQUIRE(s.n.run(scenario<memory_store>(
        s, [](setup&, auto& c) { return c.current() == dhcp::state::bound; }, seconds(60), &ok,
        memory_store{&slot})));
    REQUIRE(ok);
    REQUIRE(slot.has_value());
    CHECK(slot->address == addr(50));
  }
  {
    setup s(2);
    s.script.next_host = 60; // a DISCOVER would get .60
    REQUIRE(s.n.run(scenario<memory_store>(
        s, [](setup&, auto& c) { return c.current() == dhcp::state::bound; }, seconds(60), &ok,
        memory_store{&slot})));
    CHECK(ok);
    CHECK(s.seen.address == addr(50));
    CHECK_EQ(s.script.reboots, 1u);
    CHECK_EQ(s.script.discovers, 0u);
    CHECK(!slot.has_value()); // released on stop
  }
  {
    slot = dhcp::stored_lease{addr(50), addr(1)};
    setup s(3);
    s.script.nak_reboot = true; // moved to another network
    s.script.next_host = 70;
    REQUIRE(s.n.run(scenario<memory_store>(
        s, [](setup&, auto& c) { return c.current() == dhcp::state::bound; }, seconds(60), &ok,
        memory_store{&slot})));
    CHECK(ok);
    CHECK(s.seen.address == addr(70));
    CHECK_EQ(s.script.reboots, 1u);
    CHECK_EQ(s.script.discovers, 1u);
  }
}

TEST_CASE("dhcp: link return confirms the lease; a NAK sends the client to INIT") {
  for (bool nak : {false, true}) {
    setup s(4);
    bool ok = false, toggled = false;
    REQUIRE(s.n.run(scenario(
        s,
        [&](setup& st, setup::client_type& c) {
          if (!toggled && c.current() == dhcp::state::bound) {
            toggled = true;
            st.script.nak_reboot = nak;
            st.script.next_host = 80;
            c.link_changed(false);
            c.link_changed(true);
          }
          return toggled && st.script.reboots == 1 && c.current() == dhcp::state::bound;
        },
        seconds(60), &ok)));
    CHECK(ok);
    CHECK(s.seen.address == (nak ? addr(80) : addr(50)));
    CHECK_EQ(s.script.discovers, nak ? 2u : 1u);
  }
}

TEST_CASE("dhcp: link return without an answer keeps a running lease") {
  setup s(5);
  s.script.stop_after_bind = true;
  s.script.lease_seconds = 3600; // T1 stays far away
  bool ok = false, toggled = false;
  REQUIRE(s.n.run(scenario(
      s,
      [&](setup&, setup::client_type& c) {
        if (!toggled && c.current() == dhcp::state::bound) {
          toggled = true;
          c.link_changed(true);
        }
        return toggled && c.stats().reboots == 1 && c.current() == dhcp::state::bound &&
               c.stats().requests >= 5; // 1 to bind + 4 unanswered
      },
      seconds(100), &ok)));
  CHECK(ok);
  CHECK(s.seen.address == addr(50));
}

TEST_CASE("dhcp: options continue in file and sname under option overload") {
  std::byte d[300]{};
  d[0] = std::byte{2};
  d[1] = std::byte{1};
  d[2] = std::byte{6};
  store_be32(d + 4, 0x1234);
  store_be32(d + 16, addr(9).value);
  store_be32(d + 236, dhcp::magic_cookie);
  const std::uint8_t opts[] = {53, 1, 5, 52, 1, 3, 255};
  std::memcpy(d + 240, opts, sizeof opts);
  const std::uint8_t file[] = {51, 4, 0, 0, 0x0e, 0x10, 255}; // lease 3600 s
  std::memcpy(d + dhcp::file_offset, file, sizeof file);
  const std::uint8_t sname[] = {54, 4, 10, 0, 0, 1, 3, 4, 10, 0, 0, 254, 255};
  std::memcpy(d + dhcp::sname_offset, sname, sizeof sname);
  auto m = dhcp::parse(d);
  REQUIRE(m.has_value());
  CHECK(m->type == dhcp::message_type::ack);
  CHECK_EQ(m->lease_seconds.value_or(0), 3600u);
  CHECK(m->server_id == addr(1));
  CHECK(m->router == addr(254));
  // Overload only in the file field: sname is a name, not options.
  d[245] = std::byte{1};
  m = dhcp::parse(d);
  REQUIRE(m.has_value());
  CHECK(!m->server_id.has_value());
  // An invalid overload value, or a malformed overloaded area, rejects the message.
  d[245] = std::byte{4};
  CHECK(!dhcp::parse(d).has_value());
  d[245] = std::byte{1};
  d[dhcp::file_offset + 1] = std::byte{200};
  CHECK(!dhcp::parse(d).has_value());
}

namespace {
// The value of option `code` in a message `build` wrote, or an empty vector if absent.
std::vector<std::uint8_t> option_in(std::span<const std::byte> m, std::uint8_t code, bool* found) {
  *found = false;
  for (std::size_t i = dhcp::fixed_size + 4; i < m.size();) {
    const auto c = std::to_integer<std::uint8_t>(m[i]);
    if (c == 255)
      break;
    if (c == 0) {
      ++i;
      continue;
    }
    const auto len = std::to_integer<std::size_t>(m[i + 1]);
    if (c == code) {
      *found = true;
      std::vector<std::uint8_t> v(len);
      for (std::size_t k = 0; k < len; ++k)
        v[k] = std::to_integer<std::uint8_t>(m[i + 2 + k]);
      return v;
    }
    i += 2 + len;
  }
  return {};
}
} // namespace

TEST_CASE("dhcp: DISCOVER and REQUEST ask for parameters and 1500 octets (RFC 2132 9.8, 9.10)") {
  for (auto type : {dhcp::message_type::discover, dhcp::message_type::request}) {
    std::byte m[600]{};
    dhcp::request_fields f;
    f.type = type;
    const std::size_t n = dhcp::build(m, f);
    bool found = false;
    const auto prl = option_in(std::span(m, n), 55, &found);
    REQUIRE(found);
    CHECK(prl == (std::vector<std::uint8_t>{1, 3, 6, 51, 58, 59}));
    const auto size = option_in(std::span(m, n), 57, &found);
    REQUIRE(found);
    REQUIRE(size.size() == 2u);
    CHECK_EQ(size[0] << 8 | size[1], 1500); // at least 576
  }
}

TEST_CASE("dhcp: the host name is sent without a NUL, and not at all when empty (RFC 2132 3.14)") {
  std::byte m[600]{};
  dhcp::request_fields f;
  f.hostname = "vtr";
  std::size_t n = dhcp::build(m, f);
  bool found = false;
  const auto name = option_in(std::span(m, n), 12, &found);
  REQUIRE(found);
  CHECK(name == (std::vector<std::uint8_t>{'v', 't', 'r'})); // length 3: no NUL
  f.hostname = "";
  n = dhcp::build(m, f);
  (void)option_in(std::span(m, n), 12, &found);
  CHECK(!found); // a zero-length option 12 is not valid
}

// The generator seed has no default: forgetting it does not compile.
static_assert(!std::is_default_constructible_v<vtr::dhcp::config>);

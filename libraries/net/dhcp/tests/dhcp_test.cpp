// DHCP client against a scripted server, both on the native stack over a simulated
// segment.
//
// Sections, in order (each opens with a "// --- " banner): binding and the first DISCOVER;
// retries, NAKs, declines and conflicts; resource failures; lease life; link return and
// options; parameter requests and the host name; address probing; RFC 2131 rows.
// `tools/check.py list "dhcp: <words>"` finds a case by name.
#include <vtr/net/testing/sim_network.hpp>

#include <vtr/coro/testing/counting_frames.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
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
  unsigned ignore_renewals = 0; // silence for the first N renewal (or rebinding) requests
  std::uint32_t t1 = 0, t2 = 0; // sent as options 58 and 59 if nonzero
  unsigned broadcast_flags = 0; // client messages with the BROADCAST bit set
  unsigned ignore_requests = 0; // silence for the first N SELECTING requests
  unsigned bad_acks = 0;        // ACK the first N SELECTING requests with yiaddr bad_address
  io::ipv4_address bad_address = io::ipv4_address::broadcast();
  std::vector<std::uint8_t> extra_options; // raw options added to every OFFER and ACK
  unsigned discovers = 0, requests = 0, declines = 0, renewals = 0, reboots = 0, releases = 0;
  io::ipv4_address released{};
  bool bound = false;
  // Every client message the server received, parsed and raw, with its arrival time.
  struct seen_message {
    dhcp::message m;
    std::vector<std::byte> raw;
    instant at;
    [[nodiscard]] std::uint16_t secs() const { return load_be16(raw.data() + 8); }
  };
  std::vector<seen_message> log;
  [[nodiscard]] std::vector<const seen_message*> of(dhcp::message_type t) const {
    std::vector<const seen_message*> r;
    for (const auto& s : log)
      if (s.m.type == t)
        r.push_back(&s);
    return r;
  }
};

std::size_t reply(std::span<std::byte> out, const dhcp::message& req, dhcp::message_type type,
                  io::ipv4_address yi, std::uint32_t lease, std::uint32_t t1 = 0,
                  std::uint32_t t2 = 0, std::span<const std::uint8_t> extra = {}) {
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
    std::copy(extra.begin(), extra.end(), reinterpret_cast<std::uint8_t*>(out.data() + i));
    i += extra.size();
  }
  out[i++] = std::byte{255};
  return std::max<std::size_t>(300, i); // BOOTP's least, or more with long options
}

task<void> server(net::stack& st, server_script& sc, io::cancel_token stop) {
  auto sock = st.udp_bind(dhcp::server_port);
  fixed_buffer_pool<2048, 8> pool;
  io::ipv4_address offered{};
  while (!stop.requested()) {
    auto c = co_await sock.receive_from(pool.try_acquire(), stop);
    if (!c.status)
      co_return;
    auto m = dhcp::parse(c.buffer.bytes());
    if (!m || m->op != 1 || !m->type)
      continue;
    auto raw = c.buffer.bytes();
    sc.log.push_back({*m, {raw.begin(), raw.end()}, st.now()});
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
      n = reply(out.spare(), *m, dhcp::message_type::offer, offered, sc.lease_seconds, sc.t1, sc.t2,
                sc.extra_options);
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
        if (sc.ignore_renewals > 0) {
          --sc.ignore_renewals;
          continue;
        }
        to = {m->ciaddr, dhcp::client_port};
        if (sc.nak_renewals > 0) {
          --sc.nak_renewals;
          n = reply(out.spare(), *m, dhcp::message_type::nak, {}, 0);
          break;
        }
        n = reply(out.spare(), *m, dhcp::message_type::ack, m->ciaddr, sc.lease_seconds, sc.t1,
                  sc.t2, sc.extra_options);
        break;
      }
      if (sc.ignore_requests > 0) {
        --sc.ignore_requests;
        continue;
      }
      if (sc.nak_requests > 0) {
        --sc.nak_requests;
        n = reply(out.spare(), *m, dhcp::message_type::nak, {}, 0);
        break;
      }
      if (sc.bad_acks > 0) {
        --sc.bad_acks;
        n = reply(out.spare(), *m, dhcp::message_type::ack, sc.bad_address, sc.lease_seconds);
        break;
      }
      n = reply(out.spare(), *m, dhcp::message_type::ack, m->requested.value_or(offered),
                sc.lease_seconds, sc.t1, sc.t2, sc.extra_options);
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
    (void)co_await sock.send_to(std::move(out), to);
  }
}

// The client's frames: from `set` when a test gives one, else from the default pool. One
// allocator type for every scenario, so the client's type does not depend on it.
using frame_set =
    frame_pool_set<fixed_frame_pool<512, 8>, fixed_frame_pool<2048, 8>, fixed_frame_pool<16384, 2>>;
struct test_frames {
  frame_set* set = nullptr;
  // Requests with an explicit alignment: a coroutine frame asks for `natural`, the run
  // loop's single-instance pool for its block's alignment.
  std::size_t aligned_requests = 0;
  void* allocate(std::size_t n, std::size_t a = alloc::natural) noexcept {
    if (a != alloc::natural)
      ++aligned_requests;
    return set ? set->allocate(n, a) : alloc::default_pool::allocate(n, a);
  }
  void deallocate(void* p, std::size_t n, std::size_t a = alloc::natural) noexcept {
    if (set)
      set->deallocate(p, n, a);
    else
      alloc::default_pool::deallocate(p, n, a);
  }
};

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
  test_frames frames; // the client's coroutine frames
  duration initial_delay_max{};
  random::key client_seed{0x6468, 0x6370}; // the client's entropy
  fixed_buffer_pool<2048, 8> pool;
  ip::interface_config seen{};               // the interface when the scenario's condition held
  std::vector<ip::route> seen_routes;        // and its static routes
  std::uint16_t seen_mtu = 0;                // and its MTU
  std::uint64_t arp_requests_after_bind = 0; // the client stack's, when it first bound
  std::uint16_t seen_routes_dropped = 0;     // the lease's option 121 routes dropped
  instant started_at{}, done_at{};

  template <class Store = dhcp::no_lease_store, class Host = net::dhcp_host_adapter>
  using client_t = dhcp::client<net::legacy::udp_socket, exec::executor, Host, Store, test_frames>;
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
template <class Store = dhcp::no_lease_store, class Host = net::dhcp_host_adapter>
task<void>
scenario(setup& s,
         std::type_identity_t<std::function<bool(setup&, setup::client_t<Store, Host>&)>> until,
         duration limit, bool* ok, Store store = {}) {
  auto& client_stack = s.n.hosts[1]->net;
  auto sock = net::legacy::udp_bind(client_stack, dhcp::client_port);
  VTR_ASSERT(sock.has_value());
  Host host(client_stack);
  dhcp::config cfg{.seed = s.client_seed};
  cfg.hostname = "vtr";
  cfg.release_on_stop = s.release_on_stop;
  cfg.max_conflicts = s.max_conflicts;
  cfg.initial_delay_max = s.initial_delay_max;
  setup::client_t<Store, Host> c(*sock, s.n.ex, host, client_stack.mac(), s.pool, cfg, store,
                                 s.frames);
  net::report_address_loss(client_stack, c);
  s.n.ex.spawn(server(s.n.hosts[0]->net, s.script, s.stop.token()));
  s.n.ex.spawn(s.run_client(c));
  s.started_at = s.n.ex.now();
  const instant end = s.n.ex.now() + limit;
  bool bound = false;
  while (s.n.ex.now() < end && !until(s, c)) {
    if (!bound && c.current() == dhcp::state::bound) {
      bound = true;
      s.arp_requests_after_bind = client_stack.stats().arp_requests;
    }
    co_await s.n.ex.sleep_for(milliseconds(10));
  }
  *ok = until(s, c);
  s.seen = client_stack.interface();
  const auto routes = client_stack.static_routes();
  s.seen_routes.assign(routes.begin(), routes.end());
  s.seen_mtu = client_stack.interface_mtu();
  s.seen_routes_dropped = c.lease().routes_dropped;
  s.done_at = s.n.ex.now();
  s.client_stop.request_cancel();
  co_await s.n.ex.sleep_for(milliseconds(200));
  s.stop.request_cancel();
  co_await s.n.ex.sleep_for(milliseconds(1));
}
} // namespace

// --- binding and the first DISCOVER ------------------------------------------------------

namespace {
// Binds and renews twice; true if it did. `s.seen` holds the configured interface.
bool binds_and_renews(setup& s) {
  bool ok = false;
  return s.n.run(scenario(
             s,
             [](setup& st, setup::client_type& c) {
               return c.current() == dhcp::state::bound && st.script.renewals >= 2;
             },
             seconds(400), &ok)) &&
         ok;
}
} // namespace

TEST_CASE("dhcp: binds, configures the stack and renews at T1") {
  setup s;
  REQUIRE(binds_and_renews(s));
  auto& ifc = s.seen;
  CHECK(ifc.address == addr(50));
  CHECK_EQ(ifc.prefix_length, 24);
  CHECK(ifc.gateway == addr(1));
}

TEST_CASE("dhcp: the client's coroutine frames all come from its Frames allocator") {
  // All of them, none left behind.
  frame_set frames; // the large class for Clang -O2, which merges callee frames (HALO)
  setup s;
  s.frames.set = &frames;
  REQUIRE(binds_and_renews(s));
  // The README's figure: at most 5 frames live at once (the sum of each class's peak; 5
  // with GCC 14, 2 with Clang 20 -O2).
  CHECK(frames.pool<0>().high_water() + frames.pool<1>().high_water() +
            frames.pool<2>().high_water() <=
        5u);
  // Under an optimizing Clang the client's run is awaited at once, so it and every state
  // it awaits are elided into the test's frame (coro's VTR_CORO_AWAIT_ELIDABLE): none
  // is allocated at all.
  CHECK(frames.allocations() > 0 || vtr::testing::elides_awaited_frames);
  CHECK_EQ(frames.fallbacks(), 0u);
  CHECK_EQ(frames.in_use(), 0u);
}

TEST_CASE("dhcp: the run loop's states share one frame block") {
  // CA-8: each state's coroutine takes its frame from one single-instance block, replaced
  // only when a state's frame is larger than any before. Eight renewals are sixteen state
  // changes; without the reuse each would take a block.
  setup s;
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s,
      [](setup& st, setup::client_type& c) {
        return c.current() == dhcp::state::bound && st.script.renewals >= 8;
      },
      seconds(2000), &ok)));
  REQUIRE(ok);
  // One per growth, at most one per kind of state; none where Clang -O2 folds the state's
  // frame into the loop's (HALO).
  CHECK(s.frames.aligned_requests <= 4);
}

namespace {
duration first_discover(duration max) {
  setup s;
  s.initial_delay_max = max;
  bool ok = false;
  VTR_ASSERT(s.n.run(scenario(
      s, [](setup&, setup::client_type& c) { return c.stats().discovers >= 1; }, seconds(20),
      &ok)));
  VTR_ASSERT(ok);
  return s.done_at - s.started_at;
}
} // namespace

TEST_CASE("dhcp: with initial_delay_max zero the first DISCOVER goes at once") {
  CHECK(first_discover(duration::zero()) <= milliseconds(10)); // the boot-to-ready target
}

TEST_CASE("dhcp: initial_delay_max delays the first DISCOVER by a random time (RFC 2131 4.4.1)") {
  // More than none and at most the maximum. (This seed draws more than 500 ms, which the
  // next case relies on.)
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

// --- retries, NAKs, declines and conflicts -----------------------------------------------

TEST_CASE("dhcp: retries with exponential backoff through server silence (RFC 2131 4.1)") {
  setup s;
  s.script.ignore_discovers = 3;
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup&, setup::client_type& c) { return c.current() == dhcp::state::bound; },
      seconds(300), &ok)));
  CHECK(ok);
  CHECK_EQ(s.script.discovers, 4u);                       // 3 ignored, the fourth answered
  CHECK(s.done_at > instant{seconds(4 + 8 + 16 - 3).ns}); // 4, 8, 16 s, each +/-1 s
  CHECK(s.done_at < instant{seconds(4 + 8 + 16 + 3 + 1).ns});
}

TEST_CASE("dhcp: a NAK to the SELECTING REQUEST sends the client back to DISCOVER") {
  setup s;
  s.script.nak_requests = 1;
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup&, setup::client_type& c) { return c.current() == dhcp::state::bound; },
      seconds(300), &ok)));
  CHECK(ok);
  CHECK_EQ(s.script.discovers, 2u); // answered then NAKed, then answered and bound
  CHECK(s.seen.address != io::ipv4_address{});
}

TEST_CASE("dhcp: unanswered SELECTING REQUESTs give up after request_attempts, then DISCOVER") {
  setup s;
  s.script.ignore_requests = 4; // config::request_attempts
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup&, setup::client_type& c) { return c.current() == dhcp::state::bound; },
      seconds(300), &ok)));
  CHECK(ok);
  CHECK_EQ(s.script.discovers, 2u); // the first offer's requests all went unanswered
  CHECK_EQ(s.script.requests, 5u);  // four to the first offer, one to the second
}

TEST_CASE("dhcp: an ACK of a broadcast, multicast or zero address is not taken") {
  for (const auto bad :
       {io::ipv4_address::broadcast(), io::ipv4_address{0xe00000fbu}, io::ipv4_address{}}) {
    setup s;
    s.script.bad_acks = 1;
    s.script.bad_address = bad;
    bool ok = false;
    REQUIRE(s.n.run(scenario(
        s, [](setup&, setup::client_type& c) { return c.current() == dhcp::state::bound; },
        seconds(300), &ok)));
    CHECK(ok);
    CHECK_EQ(s.script.requests, 2u); // the bad ACK was ignored and the REQUEST sent again
    CHECK(s.seen.address == addr(50));
  }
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

// --- resource failures -------------------------------------------------------------------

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
    vtr::testing::exit_child(ran && ok && paced ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the client spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

namespace {
// The client is not converted yet: the socket's thrown io_failure comes back as its code.
using failing_socket = io::legacy_datagram_socket<io::testing::failing_datagram_socket>;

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
    vtr::testing::exit_child(paced ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the client spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

// --- lease life: renewal, expiry, release and stored leases ------------------------------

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

namespace {
// The stack's adapter, asking for BROADCAST until it binds (a link-local host's way).
struct broadcast_adapter : net::dhcp_host_adapter {
  using dhcp_host_adapter::dhcp_host_adapter;
  bool leased = false;
  void bind(const dhcp::lease_info& lease) noexcept {
    dhcp_host_adapter::bind(lease), leased = true;
  }
  [[nodiscard]] bool broadcast_replies() noexcept { return !leased; }
};
} // namespace

TEST_CASE("dhcp: a broadcast host's messages carry BROADCAST until it holds a lease (RFC 2131 "
          "4.1)") {
  CHECK(dhcp::broadcast_host<broadcast_adapter>);
  CHECK(!dhcp::broadcast_host<net::dhcp_host_adapter>);
  setup s;
  bool ok = false;
  REQUIRE(s.n.run(scenario<dhcp::no_lease_store, broadcast_adapter>(
      s,
      [](setup& st, setup::client_t<dhcp::no_lease_store, broadcast_adapter>& c) {
        return c.current() == dhcp::state::bound && st.script.renewals >= 1;
      },
      seconds(100), &ok)));
  CHECK(ok);
  const auto discovers = s.script.of(dhcp::message_type::discover);
  REQUIRE(!discovers.empty());
  CHECK_EQ(discovers[0]->m.flags, 0x8000);
  unsigned selecting = 0;
  unsigned renewing = 0;
  for (const auto* m : s.script.of(dhcp::message_type::request)) {
    // BROADCAST with no lease yet; a renewal from the lease's address takes unicast.
    CHECK_EQ(m->m.flags, m->m.ciaddr.is_any() ? 0x8000 : 0);
    ++(m->m.ciaddr.is_any() ? selecting : renewing);
  }
  CHECK_EQ(selecting, 1u);
  CHECK(renewing >= 1);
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

TEST_CASE("dhcp: a bound lease is stored, and kept when the client stops without release") {
  std::optional<dhcp::stored_lease> slot;
  bool ok = false;
  setup s;
  s.release_on_stop = false; // a restart, not a release: keep the stored lease
  REQUIRE(s.n.run(scenario<memory_store>(
      s, [](setup&, auto& c) { return c.current() == dhcp::state::bound; }, seconds(60), &ok,
      memory_store{&slot})));
  CHECK(ok);
  REQUIRE(slot.has_value());
  CHECK(slot->address == addr(50));
  CHECK(slot->server == addr(1));
}

TEST_CASE("dhcp: a stored lease is confirmed with INIT-REBOOT, without a DISCOVER (RFC 2131 3.2)") {
  std::optional<dhcp::stored_lease> slot = dhcp::stored_lease{addr(50), addr(1)};
  bool ok = false;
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

TEST_CASE("dhcp: a NAK to INIT-REBOOT replaces the stored lease through DISCOVER (RFC 2131 3.2)") {
  std::optional<dhcp::stored_lease> slot = dhcp::stored_lease{addr(50), addr(1)};
  bool ok = false;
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

// --- link return and options -------------------------------------------------------------

namespace {
// Binds, then the link goes down and up; the server ACKs or NAKs the INIT-REBOOT.
bool link_return(setup& s, bool nak) {
  bool toggled = false, ok = false;
  return s.n.run(scenario(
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
             seconds(60), &ok)) &&
         ok;
}
} // namespace

TEST_CASE("dhcp: link return confirms the lease with INIT-REBOOT (RFC 2131 3.7)") {
  setup s(4);
  CHECK(link_return(s, false));
  CHECK(s.seen.address == addr(50));
  CHECK_EQ(s.script.discovers, 1u); // only the first bind's
}

TEST_CASE("dhcp: a NAK after link return sends the client to INIT (RFC 2131 3.7)") {
  setup s(4);
  CHECK(link_return(s, true));
  CHECK(s.seen.address == addr(80));
  CHECK_EQ(s.script.discovers, 2u);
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

TEST_CASE("dhcp: of several routers offered, the first is the one gateway (decision 0022)") {
  std::byte d[300]{};
  d[0] = std::byte{2};
  d[1] = std::byte{1};
  d[2] = std::byte{6};
  store_be32(d + 4, 0x1234);
  store_be32(d + 16, addr(9).value);
  store_be32(d + 236, dhcp::magic_cookie);
  // Option 3 with three routers (RFC 2132 3.5: in order of preference).
  const std::uint8_t opts[] = {53, 1, 5, 3, 12, 10, 0, 0, 253, 10, 0, 0, 254, 10, 0, 0, 252, 255};
  std::memcpy(d + 240, opts, sizeof opts);
  auto m = dhcp::parse(d);
  REQUIRE(m.has_value());
  CHECK(m->router == addr(253));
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
// A BOOTREPLY whose options field holds `opts` (then an end option), `file` and `sname`
// holding the given bytes.
std::vector<std::byte> reply_with(std::span<const std::uint8_t> opts,
                                  std::span<const std::uint8_t> file = {},
                                  std::span<const std::uint8_t> sname = {}) {
  std::vector<std::byte> d(std::max<std::size_t>(300, 240 + opts.size() + 1));
  d[0] = std::byte{2};
  d[1] = std::byte{1};
  d[2] = std::byte{6};
  store_be32(d.data() + 4, 0x1234);
  store_be32(d.data() + 16, addr(9).value);
  store_be32(d.data() + 236, dhcp::magic_cookie);
  auto put = [&](std::size_t at, std::span<const std::uint8_t> v) {
    for (std::size_t i = 0; i < v.size(); ++i)
      d[at + i] = std::byte{v[i]};
  };
  put(240, opts);
  d[240 + opts.size()] = std::byte{255};
  put(dhcp::file_offset, file);
  put(dhcp::sname_offset, sname);
  return d;
}
} // namespace

TEST_CASE("dhcp: an option split into several instances is joined, across areas too (RFC 3396)") {
  // Server identifier 10.0.0.1 in two instances of two octets, one in the options field and
  // one in `file`; a lease time in three pieces in the options field.
  const std::uint8_t opts[] = {53, 1, 5, 52, 1, 1, 54,   2,  10, 0,
                               51, 1, 0, 51, 2, 0, 0x0e, 51, 1,  0x10};
  const std::uint8_t file[] = {54, 2, 0, 1, 255};
  auto m = dhcp::parse(reply_with(opts, file));
  REQUIRE(m.has_value());
  CHECK(m->server_id == addr(1));
  CHECK_EQ(m->lease_seconds.value_or(0), 3600u);
  // Instances are read options field first, then file, then sname (RFC 3396 section 7,
  // RFC 2131 4.1): with both overloaded, sname's piece comes last.
  const std::uint8_t opts3[] = {53, 1, 5, 52, 1, 3, 54, 1, 10};
  const std::uint8_t file3[] = {54, 2, 0, 0, 255};
  const std::uint8_t sname3[] = {54, 1, 1, 255};
  m = dhcp::parse(reply_with(opts3, file3, sname3));
  REQUIRE(m.has_value());
  CHECK(m->server_id == addr(1));
  // Two message-type options are one two-octet value, which is no message type; two
  // routers' options are one list, whose first is the router.
  const std::uint8_t twice[] = {53, 1, 5, 53, 1, 5, 3, 4, 10, 0, 0, 7, 3, 4, 10, 0, 0, 8};
  m = dhcp::parse(reply_with(twice));
  REQUIRE(m.has_value());
  CHECK(!m->type.has_value());
  CHECK(m->router == addr(7));
  // A fixed-size option whose joined length is wrong is ignored.
  const std::uint8_t wrong[] = {53, 1, 5, 51, 2, 0, 0, 51, 1, 1};
  m = dhcp::parse(reply_with(wrong));
  REQUIRE(m.has_value());
  CHECK(!m->lease_seconds.has_value());
}

TEST_CASE("dhcp: option 26 is the interface MTU, if at least 68 (RFC 2132 5.1)") {
  const std::uint8_t ok[] = {53, 1, 5, 26, 2, 0x05, 0x78}; // 1400
  auto m = dhcp::parse(reply_with(ok));
  REQUIRE(m.has_value());
  CHECK_EQ(m->mtu.value_or(0), 1400);
  const std::uint8_t edge[] = {53, 1, 5, 26, 2, 0, 68};
  m = dhcp::parse(reply_with(edge));
  REQUIRE(m.has_value());
  CHECK_EQ(m->mtu.value_or(0), 68);
  const std::uint8_t low[] = {53, 1, 5, 26, 2, 0, 67};
  m = dhcp::parse(reply_with(low));
  REQUIRE(m.has_value());
  CHECK(!m->mtu.has_value());
  const std::uint8_t len3[] = {53, 1, 5, 26, 3, 0x05, 0x78, 0};
  m = dhcp::parse(reply_with(len3));
  REQUIRE(m.has_value());
  CHECK(!m->mtu.has_value());
}

TEST_CASE("dhcp: option 121 gives classless static routes and a default route (RFC 3442)") {
  // RFC 3442 section 3's encodings: 0/0 via 10.0.0.9; 10.0.0.0/8 via 10.0.0.7 (one octet);
  // 10.17.0.0/16 (two); 10.27.129.0/24 (three); 10.229.0.128/25 (four); 10.198.122.47/32.
  const std::uint8_t opts[] = {53,  1,   5,  121, 44, 0,   10, 0,   0,  9,  8,  10, 10,  0,
                               0,   7,   16, 10,  17, 10,  0,  0,   7,  24, 10, 27, 129, 10,
                               0,   0,   7,  25,  10, 229, 0,  128, 10, 0,  0,  7,  32,  10,
                               198, 122, 47, 0,   0,  0,   0,  3,   4,  10, 0,  0,  1};
  auto m = dhcp::parse(reply_with(opts));
  REQUIRE(m.has_value());
  REQUIRE(m->has_static_routes);
  CHECK(m->default_route == addr(9));
  REQUIRE(m->route_count == 4u);
  // Five routes, four kept: the /32 takes the /8's place (the most specific are kept).
  CHECK(m->routes[0] ==
        (dhcp::static_route{io::ipv4_address::from_octets(10, 198, 122, 47), 32, {}}));
  CHECK(m->routes[1] ==
        (dhcp::static_route{io::ipv4_address::from_octets(10, 17, 0, 0), 16, addr(7)}));
  CHECK(m->routes[2] ==
        (dhcp::static_route{io::ipv4_address::from_octets(10, 27, 129, 0), 24, addr(7)}));
  CHECK(m->routes[3] ==
        (dhcp::static_route{io::ipv4_address::from_octets(10, 229, 0, 128), 25, addr(7)}));
  CHECK_EQ(m->routes_dropped, 1u); // the /8, the least specific past max_static_routes
  CHECK(m->router == addr(1));     // still parsed; the client ignores it (take_lease)
  // Split in two instances (RFC 3396), the same routes.
  const std::uint8_t split[] = {53, 1, 5, 121, 3,  0, 10, 0,   121, 7,
                                0,  9, 8, 10,  10, 0, 0,  121, 1,   7};
  m = dhcp::parse(reply_with(split));
  REQUIRE(m.has_value());
  CHECK(m->default_route == addr(9));
  REQUIRE(m->route_count == 1u);
  CHECK(m->routes[0] ==
        (dhcp::static_route{io::ipv4_address::from_octets(10, 0, 0, 0), 8, addr(7)}));
  // Malformed: the whole option is ignored (a width over 32, a route cut short, bits set
  // past the width, fewer than five octets).
  const std::uint8_t width33[] = {53, 1,  5, 121, 16, 8, 10, 10, 0, 0, 7,
                                  33, 10, 0, 0,   0,  0, 10, 0,  0, 7};
  const std::uint8_t cut[] = {53, 1, 5, 121, 8, 8, 10, 10, 0, 0, 7, 24, 10};
  const std::uint8_t bits[] = {53, 1, 5, 121, 6, 7, 11, 10, 0, 0, 7};
  const std::uint8_t tiny[] = {53, 1, 5, 121, 4, 0, 10, 0, 0};
  const std::uint8_t empty[] = {53, 1, 5, 121, 0};
  for (std::span<const std::uint8_t> bad :
       {std::span<const std::uint8_t>(width33), std::span<const std::uint8_t>(cut),
        std::span<const std::uint8_t>(bits), std::span<const std::uint8_t>(tiny),
        std::span<const std::uint8_t>(empty)}) {
    m = dhcp::parse(reply_with(bad));
    REQUIRE(m.has_value());
    CHECK(!m->has_static_routes);
    CHECK(!m->default_route.has_value());
    CHECK_EQ(m->route_count, 0u);
  }
  // A /32 route uses all four octets; a /0 none.
  const std::uint8_t host[] = {53, 1, 5, 121, 9, 32, 192, 168, 7, 7, 10, 0, 0, 7};
  m = dhcp::parse(reply_with(host));
  REQUIRE(m.has_value());
  REQUIRE(m->route_count == 1u);
  CHECK(m->routes[0] ==
        (dhcp::static_route{io::ipv4_address::from_octets(192, 168, 7, 7), 32, addr(7)}));
  CHECK(!m->default_route.has_value());
  // Of two default routes, the first is the router.
  const std::uint8_t two[] = {53, 1, 5, 121, 10, 0, 10, 0, 0, 9, 0, 10, 0, 0, 8};
  m = dhcp::parse(reply_with(two));
  REQUIRE(m.has_value());
  CHECK(m->default_route == addr(9));
}

TEST_CASE("dhcp: a lease applies option 121 over option 3, and option 26, to the stack; release "
          "removes them") {
  setup s;
  // 10.9.0.0/16 via 10.0.0.7; the default via 10.0.0.9; MTU 1400. Option 3 (10.0.0.1)
  // comes too and is ignored (RFC 3442).
  s.script.extra_options = {121, 12, 16, 10, 9, 10, 0, 0, 7, 0, 10, 0, 0, 9, 26, 2, 0x05, 0x78};
  REQUIRE(binds_and_renews(s));
  CHECK(s.seen.address == addr(50));
  CHECK(s.seen.gateway == addr(9));
  REQUIRE(s.seen_routes.size() == 1u);
  CHECK(s.seen_routes[0].destination == io::ipv4_address::from_octets(10, 9, 0, 0));
  CHECK_EQ(s.seen_routes[0].prefix_length, 16);
  CHECK(s.seen_routes[0].router == addr(7));
  CHECK_EQ(s.seen_mtu, 1400);
  auto& st = s.n.hosts[1]->net;
  CHECK(st.static_routes().empty()); // released on stop
  CHECK_EQ(st.interface_mtu(), 1500);
}

TEST_CASE("dhcp: past four option 121 routes the most specific are kept, and the lease counts "
          "the others, past 255 too (RFC 3442)") {
  // Review P9A-14: routes were kept in option order, and the count stopped at the message.
  // Six routes: /8, /32, /16, /30, /24, /32; four kept: /32, /32, /30, /24.
  const std::uint8_t six[] = {53, 1,  5,  121, 48, 8,  10, 10, 0,  0,  7,  32, 10, 1,  2,  3, 10, 0,
                              0,  7,  16, 10,  17, 10, 0,  0,  7,  30, 10, 2,  0,  4,  10, 0, 0,  7,
                              24, 10, 27, 9,   10, 0,  0,  7,  32, 10, 5,  6,  7,  10, 0,  0, 7};
  auto m = dhcp::parse(reply_with(six));
  REQUIRE(m.has_value());
  REQUIRE(m->route_count == 4u);
  CHECK_EQ(m->routes_dropped, 2u);
  std::vector<unsigned> widths;
  for (const auto& r : m->routes)
    widths.push_back(r.prefix_length);
  std::sort(widths.begin(), widths.end());
  CHECK(widths == (std::vector<unsigned>{24, 30, 32, 32}));
  // The lease carries the count to the composition.
  setup s;
  s.script.extra_options = {121, 48, 8,  10, 10, 0, 0, 7,  32, 10, 1, 2, 3,  10, 0, 0, 7,
                            16,  10, 17, 10, 0,  0, 7, 30, 10, 2,  0, 4, 10, 0,  0, 7, 24,
                            10,  27, 9,  10, 0,  0, 7, 32, 10, 5,  6, 7, 10, 0,  0, 7};
  REQUIRE(binds_and_renews(s));
  CHECK_EQ(s.seen_routes_dropped, 2u);
  CHECK_EQ(s.seen_routes.size(), 4u);
  // A long option 121 (RFC 3396: split over several instances) with 300 /32 routes: the
  // count does not wrap at 255.
  std::vector<std::uint8_t> many = {53, 1, 5};
  std::vector<std::uint8_t> routes;
  for (unsigned i = 0; i < 300; ++i) {
    const std::uint8_t r[] = {
        32, 10, 9, static_cast<std::uint8_t>(i >> 8), static_cast<std::uint8_t>(i), 10, 0, 0, 7};
    routes.insert(routes.end(), std::begin(r), std::end(r));
  }
  for (std::size_t at = 0; at < routes.size(); at += 255) {
    const std::size_t n = std::min<std::size_t>(255, routes.size() - at);
    many.push_back(121);
    many.push_back(static_cast<std::uint8_t>(n));
    many.insert(many.end(), routes.begin() + static_cast<std::ptrdiff_t>(at),
                routes.begin() + static_cast<std::ptrdiff_t>(at + n));
  }
  m = dhcp::parse(reply_with(many));
  REQUIRE(m.has_value());
  REQUIRE(m->has_static_routes);
  CHECK_EQ(m->routes_dropped, 296u);
}

TEST_CASE("dhcp: an option 26 MTU under 576 is the interface's MTU, not raised (RFC 2132 5.1)") {
  // Review P9A-7: 500 was raised to 576, above the link's MTU.
  setup s;
  s.script.extra_options = {26, 2, 0x01, 0xf4}; // 500
  REQUIRE(binds_and_renews(s));
  CHECK_EQ(s.seen_mtu, 500);
}

TEST_CASE("dhcp: a renewal that changes nothing keeps the ARP cache and sends no announcement") {
  // Review P9A-8: every ACK reconfigured the stack, which cleared the neighbours and
  // announced the address again (RFC 5227 2.3 is for a new address).
  setup s;
  s.script.t1 = 10; // renewals 10 s apart, well inside the neighbour entry's lifetime
  s.script.t2 = 100;
  REQUIRE(binds_and_renews(s));
  auto& st = s.n.hosts[1]->net;
  CHECK_EQ(s.script.renewals, 2u);
  // The first renewal (unicast) resolves the server once; the second finds it cached.
  CHECK_EQ(st.stats().arp_requests, s.arp_requests_after_bind + 1);
}

TEST_CASE("dhcp: without option 121 the first router of option 3 is the gateway, no routes") {
  setup s;
  REQUIRE(binds_and_renews(s));
  CHECK(s.seen.gateway == addr(1));
  CHECK(s.seen_routes.empty());
  CHECK_EQ(s.seen_mtu, 1500);
}

// --- parameter requests and the host name ------------------------------------------------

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
    CHECK(prl == (std::vector<std::uint8_t>{1, 121, 3, 6, 26, 51, 58, 59}));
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

TEST_CASE("dhcp: the longest message build writes is max_request_size") {
  // Every option, and a host name past the 63 octets build keeps.
  std::byte m[600]{};
  dhcp::request_fields f;
  f.type = dhcp::message_type::request;
  f.requested = addr(50);
  f.server_id = addr(1);
  f.hostname = "a-host-name-longer-than-sixty-three-octets-which-build-cuts-to-63-octets";
  CHECK_EQ(dhcp::build(std::span(m, dhcp::max_request_size), f), dhcp::max_request_size);
}

TEST_CASE("dhcp: build into a buffer shorter than max_request_size writes nothing") {
  // build wrote up to about 345 octets into whatever it was given.
  std::array<std::byte, 600> m{};
  m.fill(std::byte{0xa5});
  dhcp::request_fields f; // a short DISCOVER: 300 octets would fit, the bound is fixed
  const std::size_t n = dhcp::build(std::span(m.data(), dhcp::max_request_size - 1), f);
  CHECK_EQ(n, 0u);
  CHECK(std::ranges::all_of(m, [](std::byte b) { return b == std::byte{0xa5}; }));
}

TEST_CASE("dhcp: a pool of buffers too short for a message sends nothing, paced") {
  // The client passed a pool lease's spare() to build, whose size nothing compared with
  // what build writes. Bounded by an alarm, so a spin fails instead of hanging.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(20);
    setup s;
    fixed_buffer_pool<256, 8> small; // shorter than max_request_size
    failing_socket sock;
    net::dhcp_host_adapter host(s.n.hosts[1]->net);
    dhcp::config cfg{.seed = random::key{1, 2}};
    cfg.hostname = "vtr";
    dhcp::client<failing_socket, exec::executor, net::dhcp_host_adapter> c(
        sock, s.n.ex, host, s.n.hosts[1]->net.mac(), small, cfg);
    io::cancel_source stop;
    s.n.ex.spawn(run_failing(c, stop.token()));
    (void)s.n.run_until([&] { return s.n.ex.now() >= instant{seconds(60).ns}; });
    const auto st = c.stats();
    stop.request_cancel();
    (void)s.n.run_until([] { return false; }, milliseconds(10));
    const bool ok = sock.sends == 0 && st.discovers >= 3 && st.discovers <= 8 &&
                    st.send_short_buffer == st.discovers;
    vtr::testing::exit_child(ok ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the client spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

// --- address probing (RFC 5227) ----------------------------------------------------------

namespace {
bool bound(setup&, setup::client_type& c) { return c.current() == dhcp::state::bound; }

// Records every ARP packet on the segment, with its time.
struct arp_sniffer {
  explicit arp_sniffer(sim_network& net)
      : n(net), port(net.seg, io::mac_address{{0x02, 0, 0, 0, 0, 0x98}}) {}
  sim_network& n;
  sim::packet_port port;
  fixed_buffer_pool<2048, 16> pool;
  io::cancel_source stop;
  std::vector<std::pair<instant, ethernet::arp_packet>> seen;
  void finish() {
    stop.request_cancel();
    n.run_until([] { return false; }, milliseconds(1));
  }
  // Probes (sender IP zero) and announcements (sender IP = target IP) for `a`.
  std::vector<instant> probes(io::ipv4_address a) const {
    std::vector<instant> r;
    for (const auto& [t, p] : seen)
      if (p.sender_ip.is_any() && p.target_ip == a)
        r.push_back(t);
    return r;
  }
  std::vector<instant> announcements(io::ipv4_address a) const {
    std::vector<instant> r;
    for (const auto& [t, p] : seen)
      if (p.sender_ip == a && p.target_ip == a)
        r.push_back(t);
    return r;
  }
};

task<void> sniff(arp_sniffer& s) {
  while (!s.stop.requested()) {
    auto r = co_await s.port.receive(s.pool.try_acquire(), s.stop.token());
    if (!r.status)
      co_return;
    auto b = r.buffer.bytes();
    if (b.size() < 42 || load_be16(b.data() + 12) != ethernet::type_arp)
      continue;
    if (auto a = ethernet::parse_arp(b.subspan(14)))
      s.seen.emplace_back(s.n.ex.now(), *a);
  }
}
} // namespace

TEST_CASE(
    "dhcp: an offered address gets three probes 1-2 s apart, then announcements (RFC 5227 2.1.1)") {
  setup s;
  arp_sniffer sn(s.n);
  s.n.ex.spawn(sniff(sn));
  bool ok = false;
  REQUIRE(s.n.run(scenario(s, bound, seconds(60), &ok)));
  sn.finish();
  REQUIRE(ok);
  const auto p = sn.probes(addr(50));
  REQUIRE(p.size() == 3u); // PROBE_NUM
  const auto r = s.script.of(dhcp::message_type::request);
  REQUIRE(!r.empty());
  CHECK(p[0] - r[0]->at <= milliseconds(1000 + 10)); // a random 0 to PROBE_WAIT after the ACK
  for (int i = 1; i < 3; ++i) {
    CHECK(p[i] - p[i - 1] >= seconds(1)); // PROBE_MIN
    CHECK(p[i] - p[i - 1] <= seconds(2)); // PROBE_MAX
  }
  const auto a = sn.announcements(addr(50));
  REQUIRE(!a.empty());
  CHECK(a[0] - p[2] >= seconds(2)); // ANNOUNCE_WAIT
}

TEST_CASE("dhcp: a claim 1.5 s after the last probe is still a conflict (RFC 5227 2.1.1)") {
  // The window runs from the first probe to ANNOUNCE_WAIT (2 s) after the last.
  setup s;
  arp_sniffer sn(s.n);
  s.n.ex.spawn(sniff(sn));
  bool ok = false, claimed = false;
  REQUIRE(s.n.run(scenario(
      s,
      [&](setup& st, setup::client_type& c) {
        const auto p = sn.probes(addr(50));
        if (!claimed && p.size() == 3 && st.n.ex.now() >= p[2] + milliseconds(1500)) {
          claimed = true;
          std::vector<std::byte> arp(60);
          ethernet::write(arp, {io::mac_address::broadcast(), sn.port.mac(), ethernet::type_arp});
          ethernet::write_arp(std::span(arp).subspan(14),
                              {ethernet::arp_op::request, sn.port.mac(), addr(50), {}, addr(50)});
          auto l = sn.pool.try_acquire();
          std::memcpy(l.append(60).data(), arp.data(), 60);
          (void)sn.port.try_transmit(std::move(l));
        }
        return c.current() == dhcp::state::bound;
      },
      seconds(120), &ok)));
  sn.finish();
  REQUIRE(ok);
  CHECK(claimed);
  CHECK_EQ(s.script.declines, 1u);
  CHECK(s.seen.address == addr(51));
}

TEST_CASE("dhcp: a bound client does not probe its address again (RFC 5227 2.1)") {
  setup s;
  arp_sniffer sn(s.n);
  s.n.ex.spawn(sniff(sn));
  s.script.lease_seconds = 60;
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup& st, setup::client_type&) { return st.script.renewals >= 4; }, seconds(300),
      &ok)));
  sn.finish();
  REQUIRE(ok);
  CHECK_EQ(sn.probes(addr(50)).size(), 3u); // only before the first bind; renewals probe not
}

TEST_CASE(
    "dhcp: after max_conflicts conflicts, one attempt per rate-limit interval (RFC 5227 2.1.1)") {
  setup s;
  s.max_conflicts = 2;
  for (std::uint8_t h = 50; h <= 52; ++h)
    s.n.add_host(h); // the first three offers are all in use
  bool ok = false;
  REQUIRE(s.n.run(scenario(s, bound, seconds(300), &ok)));
  REQUIRE(ok);
  CHECK(s.seen.address == addr(53));
  const auto dec = s.script.of(dhcp::message_type::decline);
  const auto d = s.script.of(dhcp::message_type::discover);
  REQUIRE(dec.size() == 3u);
  REQUIRE(d.size() == 4u);
  CHECK(d[1]->at - dec[0]->at >= seconds(10)); // one conflict: DECLINE's 10 s wait
  CHECK(d[1]->at - dec[0]->at < seconds(60));
  CHECK(d[2]->at - dec[1]->at >= seconds(60)); // MAX_CONFLICTS reached: RATE_LIMIT_INTERVAL
  CHECK(d[3]->at - dec[2]->at >= seconds(60));
}

// --- RFC 2131 rows: message fields, xids, renewal fuzz, expiry ---------------------------

TEST_CASE("dhcp: every message carries our MAC in chaddr and no flag but BROADCAST (RFC 2131 2)") {
  setup s;
  s.script.t1 = 10; // renewals too
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup& st, setup::client_type&) { return st.script.renewals >= 1; }, seconds(60),
      &ok)));
  REQUIRE(ok);
  REQUIRE(s.script.log.size() >= 3u); // DISCOVER, REQUEST, a renewal (and the RELEASE)
  for (const auto& m : s.script.log) {
    CHECK(m.m.chaddr == s.n.hosts[1]->net.mac());
    CHECK_EQ(m.m.flags & 0x7fff, 0);
  }
}

TEST_CASE("dhcp: the SELECTING REQUEST names server and offer, and keeps secs (RFC 2131 4.3.2)") {
  setup s;
  s.script.ignore_discovers = 2; // secs has grown by the third DISCOVER
  bool ok = false;
  REQUIRE(s.n.run(scenario(s, bound, seconds(60), &ok)));
  REQUIRE(ok);
  const auto d = s.script.of(dhcp::message_type::discover);
  const auto r = s.script.of(dhcp::message_type::request);
  REQUIRE(d.size() == 3u);
  REQUIRE(!r.empty());
  CHECK(d[2]->secs() > 0u);
  CHECK_EQ(r[0]->secs(), d[2]->secs());
  CHECK(r[0]->m.server_id == addr(1));
  CHECK(r[0]->m.requested == addr(50));
  CHECK(r[0]->m.ciaddr.is_any());
  CHECK_EQ(r[0]->m.xid, d[2]->m.xid); // the same exchange
}

TEST_CASE("dhcp: every DISCOVER and REQUEST asks for the same parameters (RFC 2131 4.4.1)") {
  setup s;
  s.script.ignore_discovers = 1;
  s.script.t1 = 10;
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup& st, setup::client_type&) { return st.script.renewals >= 1; }, seconds(60),
      &ok)));
  REQUIRE(ok);
  unsigned n = 0;
  for (const auto& m : s.script.log) {
    if (m.m.type != dhcp::message_type::discover && m.m.type != dhcp::message_type::request)
      continue;
    bool found = false;
    CHECK(option_in(m.raw, 55, &found) ==
          (std::vector<std::uint8_t>{1, 121, 3, 6, 26, 51, 58, 59}));
    CHECK(found);
    ++n;
  }
  CHECK(n >= 4u); // two DISCOVERs, the SELECTING REQUEST, a renewal
}

TEST_CASE("dhcp: clients with different entropy choose different xids (RFC 2131 4.4.1)") {
  std::uint32_t xid[2]{};
  for (int i = 0; i < 2; ++i) {
    setup s;
    s.client_seed = random::key{0x6468 + static_cast<std::uint64_t>(i), 0x6370};
    bool ok = false;
    REQUIRE(s.n.run(scenario(s, bound, seconds(60), &ok)));
    const auto d = s.script.of(dhcp::message_type::discover);
    REQUIRE(!d.empty());
    xid[i] = d[0]->m.xid;
  }
  CHECK(xid[0] != xid[1]);
}

TEST_CASE("dhcp: a DECLINE names address and server; DISCOVER waits 10 s (RFC 2131 3.1.5)") {
  setup s;
  s.n.add_host(50); // already using 10.0.0.50
  bool ok = false;
  std::uint64_t declines = 0;
  REQUIRE(s.n.run(scenario(
      s,
      [&declines](setup&, setup::client_type& c) {
        declines = c.stats().declines; // the user is told (3.1.5): the count
        return c.current() == dhcp::state::bound;
      },
      seconds(120), &ok)));
  REQUIRE(ok);
  CHECK_EQ(declines, 1u);
  const auto dec = s.script.of(dhcp::message_type::decline);
  REQUIRE(dec.size() == 1u);
  CHECK(dec[0]->m.requested == addr(50));
  CHECK(dec[0]->m.server_id == addr(1));
  CHECK(dec[0]->m.ciaddr.is_any());
  const auto d = s.script.of(dhcp::message_type::discover);
  REQUIRE(d.size() == 2u);
  CHECK(d[1]->at - dec[0]->at >= seconds(10));
}

TEST_CASE("dhcp: RENEWING and REBINDING set ciaddr, omit server and address (RFC 2131 4.3.2)") {
  setup s;
  s.script.lease_seconds = 40;  // T1 20 s, T2 35 s
  s.script.ignore_renewals = 3; // unanswered renewals carry the client into REBINDING
  bool ok = false;
  REQUIRE(s.n.run(scenario(
      s, [](setup& st, setup::client_type&) { return st.script.renewals >= 5; }, seconds(120),
      &ok)));
  REQUIRE(ok);
  unsigned n = 0;
  for (const auto& m : s.script.log)
    if (m.m.type == dhcp::message_type::request && !m.m.ciaddr.is_any()) {
      CHECK(m.m.ciaddr == addr(50));
      CHECK(!m.m.server_id.has_value());
      CHECK(!m.m.requested.has_value());
      ++n;
    }
  CHECK(n >= 5u);
}

TEST_CASE("dhcp: renewal times carry a random fuzz (RFC 2131 4.4.5)") {
  duration wait[2]{};
  for (int i = 0; i < 2; ++i) {
    setup s;
    s.client_seed = random::key{0x6468, 0x6370 + static_cast<std::uint64_t>(i)};
    s.script.lease_seconds = 640; // T1 320 s, fuzz within 640/32 = 20 s either way
    bool ok = false;
    REQUIRE(s.n.run(scenario(
        s, [](setup& st, setup::client_type&) { return st.script.renewals >= 1; }, seconds(400),
        &ok)));
    REQUIRE(ok);
    const auto r = s.script.of(dhcp::message_type::request);
    REQUIRE(r.size() >= 2u);
    wait[i] = r[1]->at - r[0]->at; // SELECTING REQUEST to the first renewal
    CHECK(wait[i] >= seconds(320 - 20));
    CHECK(wait[i] <= seconds(320 + 20 + 10)); // the fuzz, and the address probe before binding
  }
  CHECK(wait[0] != wait[1]);
}

TEST_CASE("dhcp: at lease expiry the client unconfigures and returns to INIT (RFC 2131 4.4.5)") {
  setup s;
  s.script.stop_after_bind = true;
  s.script.lease_seconds = 60;
  bool ok = false;
  instant expired = instant::max();
  REQUIRE(s.n.run(scenario(
      s,
      [&expired](setup& st, setup::client_type& c) {
        if (expired == instant::max() && c.stats().expirations == 1)
          expired = st.n.ex.now();
        return expired != instant::max() && st.n.ex.now() > expired + seconds(15);
      },
      seconds(200), &ok)));
  REQUIRE(ok);
  CHECK(!s.seen.configured());
  const auto d = s.script.of(dhcp::message_type::discover);
  REQUIRE(!d.empty());
  CHECK(d.back()->at >= expired); // INIT: discovering again
}

// The generator seed has no default: forgetting it does not compile.
static_assert(!std::is_default_constructible_v<vtr::dhcp::config>);

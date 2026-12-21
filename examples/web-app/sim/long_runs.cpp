// The simulated twin's long runs and idle timeouts (twin.hpp): virtual days with renewals
// and flaps (seven on the virtio twin, two on the boards'), an idle app's wakeups, and the
// bulk services' idle timeouts and accept backoff.
#include "twin.hpp"

#include <sys/wait.h>
#include <unistd.h>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/failing.hpp>

using namespace m1_sim;

namespace {
// `periods` periods of `period` with one-hour leases (renewed every 30 minutes), light
// loss, a link flap after each of the first `periods` - 1 and a burst where all clients
// start at once. Pool, slot, timer and task counts sampled at quiet points after period 2
// and at the end must be equal. A period under 3 hours (the Pi twins under ASan) scales
// the lease (a third of the period) and the clients' think time (half to one and a half
// periods) with it, so that renewals and sessions still fall between the flaps.
void long_run(duration period, int periods, std::uint64_t seed, unsigned clients_per_host) {
  const duration lease = std::min(hours(1), duration{period.ns / 3});
  world_cfg c;
  c.seed = seed;
  c.lease_seconds = static_cast<std::uint32_t>(lease.ns / seconds(1).ns);
  c.link.loss = 0.002;
  c.link.jitter = microseconds(200);
  c.clients = {std::min(minutes(60), duration{period.ns / 2}),
               std::min(minutes(180), duration{period.ns * 3 / 2}), instant{seconds(60).ns}};
  c.clients_per_host = clients_per_host;
  sim_world w(c);
  w.start();
  // Two periods with a flap between them; then the first sample.
  w.run_for(period);
  w.flap(seconds(60));
  w.run_for(period - seconds(60) - minutes(10));
  const snapshot first = w.quiet_snapshot();
  w.report("first sample");
  const std::uint64_t ok1 = w.sh.ok;
  for (int p = 2; p < periods; ++p) {
    w.run_for(period - seconds(60));
    w.flap(seconds(60));
  }
  w.run_for(period - minutes(10));
  const snapshot last = w.quiet_snapshot();
  w.report("last sample");
  const unsigned flaps = static_cast<unsigned>(periods - 1);
  const std::int64_t total_ns = period.ns * periods;
  CHECK(w.n->w.now().ns >= total_ns);
  CHECK(first == last);
  if (!(first == last))
    std::fprintf(stderr,
                 "  pools conn %u/%u resp %u/%u mdns %u/%u dhcp %u/%u tx %u/%u nic %u/%u rx %u/%u "
                 "usb %u/%u conns %zu/%zu clients %zu/%zu timers %zu/%zu tasks %zu/%zu\n",
                 first.conn, last.conn, first.resp, last.resp, first.mdns, last.mdns, first.dhcp,
                 last.dhcp, first.tx, last.tx, first.nic_rx, last.nic_rx, first.rx, last.rx,
                 first.usb, last.usb, first.app_conns, last.app_conns, first.client_conns,
                 last.client_conns, first.timers, last.timers, first.tasks, last.tasks);
  CHECK_EQ(last.conn, 0u); // every connection buffer back
  CHECK_EQ(last.app_conns, 0u);
  // One-hour leases renewed at T1: 300 in seven days (168 hours); shorter leases as often
  // more, less one a flap (its INIT-REBOOT starts T1 again).
  CHECK(w.server_stats.renewals + flaps >=
        static_cast<std::uint64_t>(300 * total_ns / hours(168).ns * hours(1).ns / lease.ns));
  CHECK(w.app->dhcp->current() == dhcp::state::bound);
  CHECK(w.app->st->interface().address == addr(50));
  CHECK_EQ(w.server_stats.discovers, 1u);  // never lost the lease: flaps confirm it
  CHECK_EQ(w.server_stats.reboots, flaps); // one INIT-REBOOT per link return
  CHECK_EQ(w.clients_served(), w.clients_total());
  // Each client a session every two hours on average: at least one every three hours
  // between the samples (52,000 for 1,000 clients in the week's 156 hours).
  const std::int64_t between_ns = period.ns * (periods - 1);
  CHECK(w.sh.ok - ok1 >
        static_cast<std::uint64_t>(std::int64_t{w.clients_total()} * between_ns / hours(3).ns));
  CHECK_EQ(w.sh.gave_up, 0u);
  CHECK_EQ(w.sh.wrong_answers, 0u);
  CHECK_EQ(w.app->link_changes(), 2 * flaps);
  CHECK(w.app->device_clean());
}
} // namespace

// Under ASan (`sanitized`) the same days, flaps and renewals with 300 clients: its time is
// the clients' traffic, which ASan slows about fourfold.
TEST_CASE("m1-sim: seven virtual days, 1,000 clients, renewals and flaps, no growth") {
  long_run(hours(12), 14, 7, sanitized ? 30 : 100); // 7.5 days, 13 flaps
}

// The boards' twins (their drivers across many flaps and frames): periods of the board's
// length and number (12 hours, 60 in all, three flaps; on the Pi boards, whose USB path
// wakes the twin 12 times a second, 2 hours, 8 in all, two flaps), 200 clients (20 on the
// Pi boards).
TEST_CASE("m1-sim: a long run with renewals and flaps through the board's driver, no growth") {
  long_run(app_host::long_run_period, app_host::long_run_periods, 9, app_host::long_run_clients);
}

// An idle app (the lease far from renewal, the name announced, no clients): what wakes it is
// its own timers (the counter dump among them) and its board's polls, nothing else (the
// images' idle tests, m1_uefi_idle and
// m1_kernel_zcu102_idle, measure the same on QEMU). The virtio and Intel boards take their
// link changes on an interrupt (no poll); the GEM polls its PHY once a second; the Pi
// boards' USB path polls 12 times a second (board_rpi.hpp).
TEST_CASE("m1-sim: an idle app wakes only for its board's polls") {
  world_cfg c;
  c.seed = 13;
  c.clients_per_host = 0;
  c.resolve_every = hours(2); // one query at the start, then none in the window
  c.lease_seconds = 3600;     // T1 at about 30 minutes: outside the window
  sim_world w(c);
  w.start();
  w.run_for(minutes(5)); // bound, probed, announced
  REQUIRE(w.app->dhcp->current() == dhcp::state::bound);
  const auto wakeups0 = w.app_wakeups;
  const auto fired0 = w.app->own_ex.stats().timers_fired;
  const auto dumps0 = w.dumps;
  const duration window = minutes(10);
  w.run_for(window);
  CHECK(w.dumps - dumps0 >= 19u); // every 30 s
  const auto wakeups = w.app_wakeups - wakeups0;
  const auto fired = w.app->own_ex.stats().timers_fired - fired0;
  const std::uint64_t polls = app_host::idle_polls_per_minute * 10;
  std::fprintf(stderr,
               "  idle for 10 minutes: %llu wakeups, %llu timers fired (the board polls %llu)\n",
               static_cast<unsigned long long>(wakeups), static_cast<unsigned long long>(fired),
               static_cast<unsigned long long>(polls));
  CHECK_EQ(w.spins, 0u);
  // The board's polls, the counter dump every 30 s (as on the images) and at most a
  // handful of protocol timers (none are due).
  CHECK(wakeups <= polls + 20 + 5);
  CHECK(wakeups + 5 >= polls); // the polls happen: the link would be noticed
}

namespace {
// Connects to `port` and does nothing until stopped: a client that has gone silent (for
// chargen: one that never reads, so the server's sends stall on its zero window).
task<void> silent_client(exec::executor& ex, net::stack& st, io::ipv4_address server,
                         std::uint16_t port, io::cancel_token stop, bool* connected) {
  auto s = co_await net::legacy::tcp_connect(st, {server, port}, stop);
  if (!s)
    co_return;
  *connected = true;
  (void)co_await ex.sleep_for(seconds(100000), stop); // holds the connection, reads nothing
}

bool bulk_session_times_out(bool generate) {
  network n(7);
  auto& server = n.add_host(1);
  auto& client = n.add_host(2);
  auto l = net::legacy::tcp_listen(server.net, generate ? 19 : 9);
  REQUIRE(l.has_value());
  fixed_buffer_pool<2048, 32> pool;
  web_app::bulk_stats st{};
  io::cancel_source stop;
  bool connected = false;
  n.ex.spawn(vtr::web_host::serve_bulk(*l, n.ex, n.ex, pool, st, generate, 2, stop.token()));
  n.ex.spawn(silent_client(n.ex, client.net, io::ipv4_address::from_octets(10, 0, 0, 1),
                           generate ? 19 : 9, stop.token(), &connected));
  (void)n.run_until([&] { return st.active == 1; }, seconds(5));
  const bool started = connected && st.active == 1;
  (void)n.run_until([&] { return st.active == 0; }, seconds(90)); // the timeout is 30 s
  const bool ended = st.active == 0 && st.timeouts == 1;
  stop.request_cancel();
  (void)n.run_until([] { return false; }, seconds(1));
  return started && ended;
}
} // namespace

TEST_CASE("m1-sim: a silent discard client is closed after the idle timeout") {
  // The session read without a bound: one silent client held one of two sessions forever.
  CHECK(bulk_session_times_out(false));
}

TEST_CASE("m1-sim: a chargen client that stops reading is closed after the idle timeout") {
  // Its sends stalled on the client's zero window, probed for as long as it answered.
  CHECK(bulk_session_times_out(true));
}

TEST_CASE("m1-sim: a failing bulk accept backs off instead of spinning") {
  // In a forked child bounded by an alarm, so a spin fails the test instead of hanging it.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(20);
    network n(1);
    io::legacy_listener<io::testing::failing_listener> l; // no_buffer_space on every accept
    fixed_buffer_pool<2048, 4> pool;
    web_app::bulk_stats st{};
    io::cancel_source stop;
    n.ex.spawn(vtr::web_host::serve_bulk(l, n.ex, n.ex, pool, st, false, 2, stop.token()));
    (void)n.run_until([&] { return n.ex.now() >= instant{seconds(10).ns}; });
    const bool ok = l.accepts >= 90 && l.accepts <= 110 && st.accept_errors == l.accepts;
    stop.request_cancel();
    (void)n.run_until([] { return false; }, milliseconds(10));
    vtr::testing::exit_child(ok ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: the accept loop spun
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

namespace {
// Runs `body` in a forked child bounded by an alarm and checks it exited 0: a loop that
// spins on a failure raises SIGALRM instead of hanging the test.
template <class Body>
void in_bounded_child(Body body) {
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    ::alarm(30);
    vtr::testing::exit_child(body() ? 0 : 1);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!WIFSIGNALED(status)); // SIGALRM: a receive loop spun on the failure
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

// Receives on a failed port, one per port_retry, over a second of virtual time.
constexpr bool paced(std::uint64_t receives) noexcept { return receives >= 90 && receives <= 110; }
} // namespace

TEST_CASE("m1-sim: a failed raw port is counted and waited out by the flood's drain") {
  in_bounded_child([] {
    network n(3);
    sim::packet_port port(n.seg, io::mac_address{{0x02, 0, 0, 0, 0, 0xee}});
    fixed_buffer_pool<2048, 4> pool;
    attack_stats as;
    io::cancel_source stop;
    n.ex.spawn(drain(n, port, pool, as, stop.token()));
    port.fail();
    (void)n.run_until([&] { return n.ex.now() >= instant{seconds(1).ns}; });
    const bool receives_paced = paced(as.port.receives);
    // A send on the failed port is a dropped frame, counted, its lease back in the pool.
    lease frame = pool.try_acquire();
    (void)frame.append(60);
    const bool dropped = !send_frame(port, std::move(frame), as.port) && as.port.sends == 1;
    stop.request_cancel();
    (void)n.run_until([] { return false; }, milliseconds(20));
    std::fprintf(stderr, "  drain: %llu failed receives in 1 s, %llu failed sends\n",
                 static_cast<unsigned long long>(as.port.receives),
                 static_cast<unsigned long long>(as.port.sends));
    return receives_paced && dropped && pool.available() == 4 && n.ex.stats().live_tasks == 0;
  });
}

TEST_CASE("m1-sim: a failed segment port is counted and waited out by the board's bridge") {
  in_bounded_child([] {
    world_cfg c;
    c.seed = 17;
    c.clients_per_host = 0;
    sim_world w(c);
    w.start();
    w.run_for(seconds(2));
    const auto bridged = w.app->bridged;
    w.app->port.fail();
    const auto receives0 = w.app->port_failed.receives;
    w.run_for(seconds(1));
    const auto receives = w.app->port_failed.receives - receives0;
    // The board keeps sending (DHCP, mDNS): each frame it sends is dropped and counted.
    w.run_for(seconds(30));
    std::fprintf(stderr, "  bridge: %llu failed receives in 1 s, %llu failed sends\n",
                 static_cast<unsigned long long>(receives),
                 static_cast<unsigned long long>(w.app->port_failed.sends));
    return bridged > 0 && paced(receives) && w.app->port_failed.sends > 0 && w.spins == 0;
  });
}

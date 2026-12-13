// The simulated twin's long runs and idle timeouts (twin.hpp): seven virtual days with
// renewals and flaps, and the bulk services' idle timeouts and accept backoff.
#include "twin.hpp"

#include <sys/wait.h>
#include <unistd.h>
#include <vtr/io/testing/failing.hpp>

using namespace m1_sim;

TEST_CASE("m1-sim: seven virtual days, 1,000 clients, renewals and flaps, no growth") {
  world_cfg c;
  c.seed = 7;
  c.link.loss = 0.002;
  c.link.jitter = microseconds(200);
  c.clients = {minutes(60), minutes(180), instant{seconds(60).ns}};
  sim_world w(c);
  w.start();
  // Day 1 with a flap at hour 12; then the first sample.
  w.run_for(hours(12));
  w.flap(seconds(60));
  w.run_for(hours(12) - seconds(60) - minutes(10));
  const snapshot day1 = w.quiet_snapshot();
  w.report("day 1");
  const std::uint64_t ok1 = w.sh.ok;
  // Days 2 to 7, a flap every 12 hours.
  for (int half = 2; half < 14; ++half) {
    w.run_for(hours(12) - seconds(60));
    w.flap(seconds(60));
  }
  w.run_for(hours(12) - minutes(10));
  const snapshot day7 = w.quiet_snapshot();
  w.report("day 7");
  CHECK(w.n->w.now().ns >= days(7).ns);
  CHECK(day1 == day7);
  if (!(day1 == day7))
    std::fprintf(stderr,
                 "  pools conn %u/%u resp %u/%u mdns %u/%u dhcp %u/%u tx %u/%u nic %u/%u rx %u/%u "
                 "conns %zu/%zu clients %zu/%zu timers %zu/%zu tasks %zu/%zu\n",
                 day1.conn, day7.conn, day1.resp, day7.resp, day1.mdns, day7.mdns, day1.dhcp,
                 day7.dhcp, day1.tx, day7.tx, day1.nic_rx, day7.nic_rx, day1.rx, day7.rx,
                 day1.app_conns, day7.app_conns, day1.client_conns, day7.client_conns, day1.timers,
                 day7.timers, day1.tasks, day7.tasks);
  CHECK_EQ(day7.conn, 40u); // every connection buffer back
  CHECK_EQ(day7.app_conns, 0u);
  CHECK(w.server_stats.renewals >= 300u); // one-hour leases renewed at T1, 7 days
  CHECK(w.app->dhcp->current() == dhcp::state::bound);
  CHECK(w.app->st->interface().address == addr(50));
  CHECK_EQ(w.server_stats.discovers, 1u); // never lost the lease: flaps confirm it
  CHECK_EQ(w.server_stats.reboots, 13u);  // one INIT-REBOOT per link return (13 flaps)
  CHECK_EQ(w.clients_served(), w.clients_total());
  CHECK(w.sh.ok - ok1 > 50000u);
  CHECK_EQ(w.sh.gave_up, 0u);
  CHECK_EQ(w.sh.wrong_answers, 0u);
  CHECK_EQ(w.app->link_events, 26u);
}

namespace {
// Connects to `port` and does nothing until stopped: a client that has gone silent (for
// chargen: one that never reads, so the server's sends stall on its zero window).
task<void> silent_client(exec::executor& ex, net::stack& st, io::ipv4_address server,
                         std::uint16_t port, io::cancel_token stop, bool* connected) {
  auto s = co_await st.tcp_connect({server, port}, stop);
  if (!s)
    co_return;
  *connected = true;
  (void)co_await ex.sleep_for(seconds(100000), stop); // holds the connection, reads nothing
}

bool bulk_session_times_out(bool generate) {
  network n(7);
  auto& server = n.add_host(1);
  auto& client = n.add_host(2);
  auto l = server.net.tcp_listen(generate ? 19 : 9);
  REQUIRE(l.has_value());
  fixed_buffer_pool<2048, 32> pool;
  web_app::bulk_stats st{};
  io::cancel_source stop;
  bool connected = false;
  n.ex.spawn(web_app::serve_bulk(*l, n.ex, n.ex, pool, st, generate, 2, stop.token()));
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
    io::testing::failing_listener l; // no_buffer_space on every accept
    fixed_buffer_pool<2048, 4> pool;
    web_app::bulk_stats st{};
    io::cancel_source stop;
    n.ex.spawn(web_app::serve_bulk(l, n.ex, n.ex, pool, st, false, 2, stop.token()));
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

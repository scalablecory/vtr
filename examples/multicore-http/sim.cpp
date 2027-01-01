// The simulated twin of multicore-http (C-I1, C-I2): multicore_app's per-core protocol
// (inbox, wake flag, doorbell, stop and final counts by message) with one executor per
// core, all driven in one thread with the simulator, so every interleaving is fixed by
// the seed. Each core serves on its own native-stack host (the stand-in for SO_REUSEPORT:
// a connection stays on the core that accepted it); a client host spreads its connections
// over the cores. The doorbell posts the waiting pump to its own core's executor, as the
// eventfd completion does on that core's ring.
#include "multicore_app.hpp"

#include <vtr/net/testing/sim_network.hpp>

#include <coroutine>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using multicore_app::message;

namespace {

using network = net::testing::sim_network;
constexpr std::uint16_t http_port = 80;
constexpr unsigned connections_per_core = 8;
constexpr std::uint8_t client_octet = 100;

// A doorbell on the owner core's executor. `fail_waits` waits fail at once (the eventfd
// read refused): the pump must back off and count them, not spin.
struct sim_bell {
  struct result {
    io::result<std::size_t> status;
  };
  exec::executor* ex = nullptr;
  exec::schedule_node node;
  bool rung = false, waiting = false;
  unsigned fail_waits = 0;

  void ring() noexcept {
    if (waiting) {
      waiting = false;
      ex->post(node);
    } else {
      rung = true;
    }
  }
  struct awaiter {
    sim_bell* b;
    bool failed = false;
    bool await_ready() noexcept {
      if (b->fail_waits > 0) {
        --b->fail_waits;
        failed = true;
        return true;
      }
      if (b->rung) {
        b->rung = false;
        return true;
      }
      return false;
    }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      b->node.handle = h;
      b->waiting = true;
    }
    result await_resume() noexcept {
      if (failed)
        return {std::unexpected(io::error::io_failure)};
      return {std::size_t{1}};
    }
  };
  awaiter wait() noexcept { return {this}; }
};

using core = multicore_app::core<sim_bell>;
using core_server = multicore_app::core_server<connections_per_core>;

struct group {
  std::vector<std::unique_ptr<core>> cores;
  std::atomic<std::uint64_t> total{0};
  unsigned senders_done = 0;
  // One thread: a full inbox would never drain while we wait. The messages are a stop per
  // core and a count per core, far below the 64 slots.
  static void inbox_full() noexcept {
    std::fputs("inbox full in the simulator\n", stderr);
    std::abort();
  }
  void sent_last() noexcept { ++senders_done; }
};

struct net_connector {
  using stream_type = net::legacy::tcp_stream;
  net::stack* st;
  auto operator()(io::ipv4_endpoint to) const { return net::legacy::tcp_connect(*st, to); }
};

// Spreads `connections` over the cores, `per_connection` requests each.
task<void> client(net::stack& st, exec::executor& ex, std::size_t cores, std::size_t first,
                  int connections, int per_connection, int* ok, int* done) {
  for (int i = 0; i < connections; ++i) {
    const auto to = static_cast<std::uint8_t>(1 + (first + static_cast<std::size_t>(i)) % cores);
    co_await multicore_app::load(net_connector{&st}, ex, {net::testing::addr(to), http_port}, 1,
                                 per_connection, ok);
  }
  ++*done;
}

struct outcome {
  int answered = 0;
  std::uint64_t total = 0, rings = 0, bell_failures = 0, failures_left = 0;
  std::uint64_t most_failures = 0; // bell failures of the core that took the most
  time::duration elapsed{};        // virtual time of the whole run
  unsigned serving = 0, cores_failed = 0;
  bool loaded = false, stopped = false, drained = false;
};

// `cores` cores; `clients` clients, each with `connections` connections of `per` requests.
outcome run(std::uint64_t seed, sim::link_config link, std::size_t cores, int clients,
            int connections, int per, unsigned fail_waits = 0) {
  // The servers' pools outlive the network, whose stacks hold leases until they go; the
  // executors are emptied (drained) before they go.
  std::vector<std::unique_ptr<core_server>> servers;
  std::vector<std::unique_ptr<exec::executor>> exs;
  group g;
  network n(seed, link);
  std::vector<std::optional<net::legacy::tcp_listener>> listeners;
  for (std::size_t i = 0; i < cores; ++i) {
    auto& h = n.add_host(static_cast<std::uint8_t>(1 + i));
    exs.push_back(std::make_unique<exec::executor>(time::clock_ref(n.clock)));
    g.cores.push_back(std::make_unique<core>());
    auto& c = *g.cores.back();
    c.index = static_cast<std::uint16_t>(i);
    c.bell.ex = exs.back().get();
    c.bell.fail_waits = fail_waits;
    servers.push_back(std::make_unique<core_server>());
    servers.back()->h.served = &c.served;
    auto l = net::legacy::tcp_listen(h.net, http_port);
    REQUIRE(l.has_value());
    listeners.emplace_back(std::move(*l));
  }
  auto& client_host = n.add_host(client_octet);
  for (std::size_t i = 0; i < cores; ++i)
    exs[i]->spawn(multicore_app::core_main(g, *g.cores[i], *exs[i], *listeners[i], *servers[i]));

  // The network's pass, and every core's executor.
  auto run_until = [&](auto done, time::duration limit) {
    const time::instant end = n.w.now() + limit;
    while (!done()) {
      bool again = n.pass();
      for (auto& e : exs)
        again |= exec::turn(*e);
      again |= n.ex.has_ready();
      for (auto& e : exs)
        again |= e->has_ready(); // a core may have rung one that had its turn
      if (again || done())
        continue;
      time::instant d = n.deadline();
      for (auto& e : exs)
        d = std::min(d, e->next_timer());
      if (d == time::instant::max() && n.w.pending_events() == 0)
        return false;
      if (std::min(d, n.w.next_event()) > end)
        return false;
      n.w.wait(d);
    }
    return true;
  };

  outcome out;
  const time::instant start = n.w.now();
  int done = 0;
  for (int k = 0; k < clients; ++k)
    n.ex.spawn(client(client_host.net, n.ex, cores, static_cast<std::size_t>(k), connections, per,
                      &out.answered, &done));
  out.loaded = run_until([&] { return done == clients; }, time::seconds(600));
  // Stop every core by message; core 0 last, so the others' final counts reach it.
  for (std::size_t i = cores; i-- > 0;)
    multicore_app::send(g, i, {message::stop, 0, 0});
  out.stopped = run_until([&] { return g.senders_done == cores; }, time::seconds(60));
  out.drained = run_until(
      [&] {
        for (auto& e : exs)
          if (e->stats().live_tasks != 0)
            return false;
        return n.ex.stats().live_tasks == 0;
      },
      time::seconds(120));
  out.total = g.total.load();
  out.elapsed = n.w.now() - start;
  for (auto& c : g.cores) {
    out.most_failures = std::max(out.most_failures, c->bell_failures);
    out.serving += c->served > 0 ? 1 : 0;
    out.rings += c->rings_sent.load();
    out.bell_failures += c->bell_failures;
    out.failures_left += c->bell.fail_waits;
    out.cores_failed += c->bell_failures > 0 ? 1 : 0;
  }
  return out;
}

void report(const char* what, const outcome& o) {
  std::printf("%s: %d answered, total %llu, %u serving, %llu rings, %llu bell failures\n", what,
              o.answered, static_cast<unsigned long long>(o.total), o.serving,
              static_cast<unsigned long long>(o.rings),
              static_cast<unsigned long long>(o.bell_failures));
}

} // namespace

// Every core serves, the counts reach core 0 by message and add up, and the sleeping
// cores were woken by their doorbells.
TEST_CASE("multicore-sim: three cores serve, stop by message and add their counts up") {
  const auto o = run(1, {}, 3, 3, 4, 5);
  report("clean", o);
  CHECK(o.loaded);
  CHECK(o.stopped);
  CHECK(o.drained);
  CHECK_EQ(o.answered, 60);
  CHECK_EQ(o.total, 60u);
  CHECK_EQ(o.serving, 3u);
  CHECK(o.rings >= 3); // each core slept and was rung at least for its stop
  CHECK_EQ(o.bell_failures, 0u);
}

TEST_CASE("multicore-sim: the protocol holds under loss, duplication and reordering") {
  for (std::uint64_t seed = 1; seed <= 4; ++seed) {
    sim::link_config link;
    link.loss = 0.03;
    link.duplicate = 0.03;
    link.jitter = time::microseconds(300);
    const auto o = run(500 + seed, link, 4, 4, 3, 4);
    report("faults", o);
    CHECK(o.loaded);
    CHECK(o.stopped);
    CHECK(o.drained);
    CHECK_EQ(o.answered, 48);
    CHECK_EQ(o.total, 48u);
    CHECK_EQ(o.serving, 4u);
  }
}

// Doorbell waits that fail at once: each failure is counted and the cores still stop and
// count right, without losing a message. The load ends within a few virtual
// milliseconds, so a core may take its stop with failures left.
TEST_CASE("multicore-sim: failing doorbell waits are counted and survived") {
  const auto o = run(2, {}, 2, 2, 2, 3, 3);
  report("failing bells", o);
  CHECK(o.loaded);
  CHECK(o.stopped);
  CHECK(o.drained);
  CHECK_EQ(o.answered, 12);
  CHECK_EQ(o.total, 12u);
  CHECK_EQ(o.cores_failed, 2u);
  CHECK_EQ(o.bell_failures + o.failures_left, 6u); // every failure taken was counted
}

// M3 review M3N-10: a bell that keeps failing is waited on at most once per millisecond
// of virtual time (the backoff), not as fast as the loop can go. A spin would take all
// 5000 failures at once, in no virtual time.
TEST_CASE("multicore-sim: a bell that keeps failing is backed off, not spun on") {
  const auto o = run(4, {}, 2, 2, 2, 3, 5000);
  report("bells failing for good", o);
  CHECK(o.loaded);
  CHECK(o.stopped);
  CHECK(o.drained);
  CHECK_EQ(o.total, 12u);
  CHECK(o.most_failures > 0);
  CHECK(o.most_failures <= static_cast<std::uint64_t>(o.elapsed.ns / 1'000'000) + 1);
}

// One core: no messages but its own stop; total is its own count.
TEST_CASE("multicore-sim: a single core stops on its own stop message") {
  const auto o = run(3, {}, 1, 1, 2, 2);
  CHECK(o.stopped);
  CHECK(o.drained);
  CHECK_EQ(o.total, 4u);
}

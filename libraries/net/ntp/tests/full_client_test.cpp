// The full NTP client's driver (full_client.hpp) in the simulator: several servers polled
// at once on one socket, replies routed by source and origin timestamp, the clock
// stepped and slewed through steered_clock, and the failures of its resources.
#include <vector>

#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/ntp/full_client.hpp>
#include <vtr/ntp/server.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using ntp::duration;
using ntp::instant;

namespace {
const ntp::leap_table leaps = ntp::leap_table::builtin();

instant tai(std::int64_t y, unsigned mo, unsigned d) {
  return *leaps.to_tai({timebase::days_from_civil(y, mo, d) * 86400, 0, false});
}

// A server's clock `skew` ahead of the world's.
struct server_clock {
  const sim::world* w;
  instant base;
  duration skew{};
  ntp::server_status st{.synchronized = true, .stratum = 1, .reference_id = ntp::code("GPS\0")};
  instant tai_now() const { return base + skew + duration::nanoseconds(w->now().ns); }
  ntp::server_status status() const { return st; }
};

// The client's clock: the world's time through a steered_clock, so adjustments apply.
struct client_clock {
  const sim::world* w;
  instant base;
  ntp::steered_clock steer{};
  instant raw() const { return base + duration::nanoseconds(w->now().ns); }
  instant tai_now() const { return steer.at(raw()); }
};

using server_t = ntp::server<sim::datagram_socket, exec::executor, server_clock>;
using client_t = ntp::full_client<sim::datagram_socket, exec::executor, client_clock, 8>;

struct fixture {
  explicit fixture(sim::datagram_config dc = {}, std::uint64_t seed = 7)
      : w(seed), b(w), net(b, dc), vc(w), ex(time::clock_ref(vc)),
        cclock{&w, tai(2026, 12, 11), ntp::steered_clock(tai(2026, 12, 11))} {}
  sim::world w;
  sim::io_backend b;
  sim::datagram_network net;
  sim::virtual_clock vc;
  exec::fixed_executor<32> ex;
  fixed_buffer_pool<2048, 16> pool;
  client_clock cclock;
  ntp::engine_config ecfg{.seed = random::key{0x1111, 0x2222}};
  ntp::full_client_stats stats;
  io::cancel_source stop;
  std::vector<server_clock> sclocks;
  std::vector<ntp::server_stats> sstats = std::vector<ntp::server_stats>(8);
  ntp::server_config scfg{.seed = random::key{1, 2}, .burst = 16};

  ~fixture() { finish(); }
  // Ends every task; a test calls it before its own locals that the tasks write to go
  // out of scope.
  void finish() {
    stop.request_cancel();
    (void)run_until([this] { return ex.stats().live_tasks == 0; }, time::seconds(60));
  }
  template <class Done>
  bool run_until(Done&& done, time::duration limit) {
    const auto end = w.now() + limit;
    while (!done()) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(64) > 0;
      progress |= w.poll();
      if (progress)
        continue;
      const auto d = std::min(ex.next_timer(), w.next_event());
      if (d == time::instant::max() || d > end)
        return false;
      w.wait(d);
    }
    return true;
  }
  static io::ipv4_endpoint server_ep(std::size_t i) {
    return {io::ipv4_address::from_octets(10, 0, 1, static_cast<std::uint8_t>(1 + i)), ntp::port};
  }
};

task<void> serve(fixture& f, std::size_t i) {
  auto s = sim::datagram_socket::bind(f.net, fixture::server_ep(i));
  VTR_ASSERT(s.has_value());
  server_t srv(*s, f.ex, f.sclocks[i], leaps, f.pool, f.scfg, f.sstats[i]);
  co_await srv.run(f.stop.token());
}

struct adjust_log {
  fixture* f;
  unsigned steps = 0, slews = 0;
};
void on_adjust(void* ctx, const ntp::adjustment& a) noexcept {
  auto* log = static_cast<adjust_log*>(ctx);
  log->f->cclock.steer.apply(a, log->f->cclock.raw());
  if (a.what == ntp::adjustment::kind::stepped)
    ++log->steps;
  else
    ++log->slews;
}

task<void> run_client(fixture& f, std::size_t servers, adjust_log* log, ntp::full_client_end* end,
                      client_t** out) {
  auto cs = sim::datagram_socket::bind(f.net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0});
  VTR_ASSERT(cs.has_value());
  client_t c(*cs, f.ex, f.cclock, leaps, f.pool, f.ecfg, f.stats);
  for (std::size_t i = 0; i < servers; ++i)
    VTR_ASSERT(c.add_server(fixture::server_ep(i), 0x0a000101u + static_cast<std::uint32_t>(i)));
  *out = &c;
  *end = co_await c.run(&on_adjust, log, f.stop.token());
  *out = nullptr;
}

double clock_error(const fixture& f) {
  return ntp::to_seconds(f.cclock.tai_now() - f.cclock.raw());
}
} // namespace

TEST_CASE("full client: four servers at once on one socket; the clock is stepped, then slewed") {
  fixture f({time::microseconds(500), time::microseconds(200), 0.0, 0.0});
  // The servers agree on true time 1.5 s ahead of the client's clock.
  for (std::size_t i = 0; i < 4; ++i)
    f.sclocks.push_back({&f.w, tai(2026, 12, 11), duration::ratio(3, 2)});
  for (std::size_t i = 0; i < 4; ++i)
    f.ex.spawn(serve(f, i));
  adjust_log log{&f};
  ntp::full_client_end end{};
  client_t* c = nullptr;
  f.ex.spawn(run_client(f, 4, &log, &end, &c));
  (void)f.run_until([] { return false; }, time::seconds(600));
  REQUIRE(c != nullptr);
  CHECK_EQ(log.steps, 1u);
  CHECK(log.slews > 4u);
  // Within a millisecond of the servers after ten minutes (the paths are symmetric).
  const double err = clock_error(f) - 1.5;
  CHECK(err < 1e-3 && err > -1e-3);
  for (std::size_t i = 0; i < 4; ++i) {
    CHECK(f.sstats[i].replies >= 5u); // a burst of four, then the polls
    CHECK(c->state().reach(i) != 0);
  }
  CHECK(c->state().has_system_peer());
  CHECK(c->status().synchronized);
  CHECK_EQ(c->status().stratum, 2);
  // Named by the reference ID given with the system peer's address (RFC 5905 7.3).
  const std::uint32_t ref = c->status().reference_id;
  CHECK(ref == 0x0a000101u + static_cast<std::uint32_t>(c->state().system_peer()));
  CHECK_EQ(f.stats.unknown_source, 0u);
  f.finish();
  CHECK(end == ntp::full_client_end::canceled);
}

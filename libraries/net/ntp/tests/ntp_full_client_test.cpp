// The full NTP client's driver (full_client.hpp) in the simulator: several servers polled
// at once on one socket, replies routed by source and origin timestamp, the clock
// stepped and slewed through steered_clock, and the failures of its resources.
#include <coroutine>
#include <cstdio>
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

// A server's clock `skew` ahead of the world's, running `rate` fast.
struct server_clock {
  const sim::world* w;
  instant base;
  duration skew{};
  ntp::server_status st{.synchronized = true, .stratum = 1, .reference_id = ntp::code("GPS\0")};
  double rate = 0.0;
  instant tai_now() const {
    const auto ns = w->now().ns;
    return base + skew + duration::nanoseconds(ns) +
           ntp::from_seconds(rate * static_cast<double>(ns) * 1e-9);
  }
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

using server_t = ntp::server<sim::legacy::datagram_socket, exec::executor, server_clock>;
using client_t = ntp::full_client<sim::legacy::datagram_socket, exec::executor, client_clock, 8>;

struct fixture {
  explicit fixture(sim::datagram_config dc = {}, std::uint64_t seed = 7)
      : w(seed), b(w), net(b, dc), vc(w), ex(time::clock_ref(vc)),
        cclock{&w, tai(2026, 12, 11), ntp::steered_clock(tai(2026, 12, 11))} {}
  sim::world w;
  sim::io_backend b;
  sim::datagram_network net;
  sim::virtual_clock vc;
  exec::executor ex;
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
  auto s = sim::legacy::datagram_socket::bind(f.net, fixture::server_ep(i));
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
  auto cs =
      sim::legacy::datagram_socket::bind(f.net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0});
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

// An awaiter owning the task it runs (a socket operation done by a coroutine).
template <class R>
struct task_awaiter {
  vtr::task<R> t;
  bool await_ready() const noexcept { return false; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
    t.handle().promise().continuation = caller;
    return t.handle();
  }
  R await_resume() noexcept { return t.handle().promise().take(); }
};

// A host's software stamps: a send's completion reaches the sender a scheduling delay
// after the datagram left (on a loaded Linux host, io_uring's completion is reaped 70 us
// to a few hundred later). The delay here is 50 us, and on one send in four up to 400 us
// more, from a fixed seed.
struct late_send_socket {
  using endpoint_type = io::ipv4_endpoint;
  sim::legacy::datagram_socket* s;
  exec::executor* ex;
  std::uint64_t state = 0x9e3779b97f4a7c15u;

  auto receive_from(vtr::lease l, io::cancel_token t = {}) {
    return s->receive_from(std::move(l), t);
  }
  task_awaiter<io::completion<std::size_t>> send_to(vtr::lease l, io::ipv4_endpoint to,
                                                    io::cancel_token t = {}) {
    return {send_late(std::move(l), to, t)};
  }
  io::ipv4_endpoint local_endpoint() const noexcept { return s->local_endpoint(); }

private:
  std::uint64_t next() noexcept {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
  }
  vtr::task<io::completion<std::size_t>> send_late(vtr::lease l, io::ipv4_endpoint to,
                                                   io::cancel_token t) {
    auto c = co_await s->send_to(std::move(l), to, t);
    std::int64_t lag = 50'000;
    if (next() % 4 == 0)
      lag += static_cast<std::int64_t>(next() % 400'000);
    (void)co_await io::pause_until(*ex, ex->now() + time::nanoseconds(lag), t);
    co_return c;
  }
};
static_assert(io::datagram_socket<late_send_socket>);

using late_client_t = ntp::full_client<late_send_socket, exec::executor, client_clock, 8>;

struct estimate_log {
  fixture* f;
  const ntp::engine<8>* eng = nullptr;
  double worst_after_40 = 0.0; // the largest |frequency estimate - 30 ppm| from 40 s on
};
void on_estimate(void* ctx, const ntp::adjustment& a) noexcept {
  auto* log = static_cast<estimate_log*>(ctx);
  log->f->cclock.steer.apply(a, log->f->cclock.raw());
  if (log->eng != nullptr && log->f->w.now().ns >= 40'000'000'000) {
    const double e = log->eng->discipline().frequency_estimate() - 30e-6;
    log->worst_after_40 = e < 0 ? (-e > log->worst_after_40 ? -e : log->worst_after_40)
                                : (e > log->worst_after_40 ? e : log->worst_after_40);
  }
}
task<void> run_late_client(fixture& f, estimate_log* log) {
  auto cs =
      sim::legacy::datagram_socket::bind(f.net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0});
  VTR_ASSERT(cs.has_value());
  late_send_socket ls{&*cs, &f.ex};
  late_client_t c(ls, f.ex, f.cclock, leaps, f.pool, f.ecfg, f.stats);
  VTR_ASSERT(c.add_server(fixture::server_ep(0), 0x0a000101u));
  log->eng = &c.state();
  (void)co_await c.run(&on_estimate, log, f.stop.token());
  log->eng = nullptr;
}
} // namespace

// The chrony comparison's setting (ntp_full_interop_chrony) with the host's late send
// completions: one server 0.25 s ahead and 30 ppm fast, 100 us each way, polled every
// 2 s. A request's T1 read after its send completed is late by the completion delay, which
// shortens the measured delay while it moves the offset by half of it: the late samples
// look like the best ones (least delay, least variance) and carry the error. A T1 read
// before the send can only be early, which lengthens the delay, as a late T2 or T4 does.
TEST_CASE("full client: a late send completion does not bias T1; the frequency holds 1 ppm") {
  fixture f({time::microseconds(100), time::duration::zero(), 0.0, 0.0});
  f.ecfg.min_poll = 1;
  f.ecfg.max_poll = 1;
  f.sclocks.push_back({&f.w, tai(2026, 12, 11), ntp::from_seconds(0.25)});
  f.sclocks[0].rate = 30e-6;
  f.ex.spawn(serve(f, 0));
  estimate_log log{&f};
  f.ex.spawn(run_late_client(f, &log));
  (void)f.run_until([] { return false; }, time::seconds(120));
  // The server's time minus the world's now (the run ends at its last event).
  const double ahead = 0.25 + 30e-6 * static_cast<double>(f.w.now().ns) * 1e-9;
  const double te = clock_error(f) - ahead;
  std::printf("late send completions: largest frequency estimate error from 40 s %.2f ppm, "
              "time error %.1f us\n",
              log.worst_after_40 * 1e6, te * 1e6);
  // With T1 read after the send: 2.8 ppm and 54 us.
  CHECK(log.worst_after_40 < 0.5e-6);
  CHECK(te < 20e-6 && te > -20e-6);
  f.finish();
}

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

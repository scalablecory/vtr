// The full NTP client's driver (full_client.hpp) in the simulator: several servers polled
// at once on one socket, replies routed by source and origin timestamp, the clock
// stepped and slewed through steered_clock, and the failures of its resources.
#include <algorithm>
#include <coroutine>
#include <cstdio>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/ntp/full_client.hpp>
#include <vtr/ntp/pool.hpp>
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
  // When set: the client, whose snapshot's system offset each step records in `after_step`.
  client_t* const* client = nullptr;
  double step = 0.0, after_step = 0.0;
};
void on_adjust(void* ctx, const ntp::adjustment& a) noexcept {
  auto* log = static_cast<adjust_log*>(ctx);
  log->f->cclock.steer.apply(a, log->f->cclock.raw());
  if (a.what == ntp::adjustment::kind::stepped) {
    ++log->steps;
    log->step = a.step;
    if (log->client != nullptr && *log->client != nullptr)
      log->after_step = (*log->client)->snapshot().system.offset;
  } else {
    ++log->slews;
  }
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

// A server that answers every request with a kiss-o'-death `code` (RFC 5905 7.4).
task<void> kiss_server(fixture& f, std::size_t i, std::uint32_t code) {
  auto s = sim::legacy::datagram_socket::bind(f.net, fixture::server_ep(i));
  VTR_ASSERT(s.has_value());
  while (!f.stop.token().requested()) {
    vtr::lease in = f.pool.try_acquire();
    VTR_ASSERT(!in.empty());
    auto c = co_await s->receive_from(std::move(in), f.stop.token());
    if (!c.status)
      break;
    const auto rq = ntp::decode(c.buffer.bytes());
    if (!rq)
      continue;
    ntp::packet k;
    k.leap = 3;
    k.mode = 4;
    k.stratum = 0;
    k.reference_id = code;
    k.origin = rq->transmit;
    k.receive = rq->transmit;
    k.transmit = rq->transmit;
    vtr::lease out = f.pool.try_acquire();
    VTR_ASSERT(!out.empty());
    out.commit(static_cast<std::uint32_t>(ntp::encode(k, out.spare())));
    (void)co_await s->send_to(std::move(out), c.status->source, f.stop.token());
  }
}

// What on_event heard.
struct event_log {
  adjust_log adjust;
  std::vector<ntp::association_event> events;
  client_t** client = nullptr;
  std::vector<io::ipv4_endpoint> servers; // each event's server, read in the callback
};
void on_adjust_events(void* ctx, const ntp::adjustment& a) noexcept {
  on_adjust(&static_cast<event_log*>(ctx)->adjust, a);
}
void on_event(void* ctx, const ntp::association_event& e) noexcept {
  auto* log = static_cast<event_log*>(ctx);
  log->events.push_back(e);
  log->servers.push_back((*log->client)->server(e.association));
}

task<void> run_events_client(fixture& f, std::size_t servers, event_log* log, client_t** out) {
  auto cs =
      sim::legacy::datagram_socket::bind(f.net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0});
  VTR_ASSERT(cs.has_value());
  client_t c(*cs, f.ex, f.cclock, leaps, f.pool, f.ecfg, f.stats);
  for (std::size_t i = 0; i < servers; ++i)
    VTR_ASSERT(c.add_server(fixture::server_ep(i), 0x0a000101u + static_cast<std::uint32_t>(i)));
  *out = &c;
  log->client = out;
  (void)co_await c.run(&on_adjust_events, &on_event, log, f.stop.token());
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

TEST_CASE("full client: after a step the system offset is what the step left, not the step") {
  fixture f({time::microseconds(500), time::microseconds(200), 0.0, 0.0});
  // The servers agree on true time 1.5 s ahead of the client's clock: one step of 1.5 s.
  for (std::size_t i = 0; i < 4; ++i)
    f.sclocks.push_back({&f.w, tai(2026, 12, 11), duration::ratio(3, 2)});
  for (std::size_t i = 0; i < 4; ++i)
    f.ex.spawn(serve(f, i));
  client_t* c = nullptr;
  adjust_log log{&f};
  log.client = &c;
  ntp::full_client_end end{};
  f.ex.spawn(run_client(f, 4, &log, &end, &c));
  REQUIRE(f.run_until([&] { return log.steps == 1u; }, time::seconds(60)));
  CHECK(log.step > 1.4 && log.step < 1.6);
  CHECK(log.after_step < 1e-3 && log.after_step > -1e-3);
  // Read again before the next selection: unchanged.
  REQUIRE(c != nullptr);
  CHECK_EQ(c->snapshot().system.offset, log.after_step);
  f.finish();
}

TEST_CASE("full client: a snapshot gives the system's and each source's state and server") {
  fixture f({time::microseconds(500), time::microseconds(200), 0.0, 0.0});
  for (std::size_t i = 0; i < 4; ++i)
    f.sclocks.push_back({&f.w, tai(2026, 12, 11), duration::ratio(3, 2)});
  for (std::size_t i = 0; i < 4; ++i)
    f.ex.spawn(serve(f, i));
  adjust_log log{&f};
  ntp::full_client_end end{};
  client_t* c = nullptr;
  f.ex.spawn(run_client(f, 4, &log, &end, &c));
  REQUIRE(f.run_until([&] { return c != nullptr; }, time::seconds(1)));
  // Before any reply: four pending sources, unsynchronized.
  auto before = c->snapshot();
  CHECK(!before.system.synchronized);
  CHECK_EQ(before.system.stratum, 16);
  CHECK(!before.system.since_update.has_value());
  CHECK(!before.system.system_peer.has_value());
  CHECK_EQ(before.system.sources, 4u);
  CHECK(before.sources[0].state == ntp::source_state::pending);
  (void)f.run_until([] { return false; }, time::seconds(600));
  REQUIRE(c != nullptr);
  const auto snap = c->snapshot();
  const auto& sys = snap.system;
  CHECK(sys.synchronized);
  CHECK_EQ(sys.stratum, 2);
  CHECK_EQ(sys.leap, 0);
  CHECK_EQ(sys.sources, 4u);
  REQUIRE(sys.system_peer.has_value());
  CHECK(snap.sources[*sys.system_peer].state == ntp::source_state::selected);
  REQUIRE(sys.since_update.has_value());
  CHECK(*sys.since_update >= 0.0);
  CHECK(*sys.since_update < 1024.0);
  CHECK(sys.offset < 1e-3 && sys.offset > -1e-3);
  CHECK(sys.steps == 1u);
  // The discipline's frequency, estimated: never exactly zero after its updates.
  CHECK(sys.frequency == c->state().discipline().frequency());
  CHECK(sys.frequency != 0.0);
  CHECK(sys.root_delay > 0.0);
  CHECK(sys.root_dispersion > 0.0);
  for (std::size_t i = 0; i < 4; ++i) {
    const auto& src = snap.sources[i];
    CHECK(snap.servers[i] == fixture::server_ep(i));
    CHECK_EQ(src.reach, 0xff);
    CHECK_EQ(src.stratum, 1);
    CHECK(src.has_sample);
    CHECK(src.delay > 0.0);
    CHECK(src.offset < 1e-3 && src.offset > -1e-3);
    CHECK(src.sent >= src.accepted);
    CHECK(src.accepted >= 5u);
    CHECK((src.state == ntp::source_state::selected || src.state == ntp::source_state::combined ||
           src.state == ntp::source_state::outlier));
  }
  for (std::size_t i = 4; i < 8; ++i)
    CHECK(snap.sources[i].state == ntp::source_state::unused);
  CHECK(std::string_view(ntp::name(ntp::source_state::falseticker)) == "falseticker");
  f.finish();
}

TEST_CASE("full client: on_event reports state changes, a DENY kiss and a removed server") {
  fixture f({time::microseconds(500), time::microseconds(200), 0.0, 0.0});
  for (std::size_t i = 0; i < 3; ++i)
    f.sclocks.push_back({&f.w, tai(2026, 12, 11), duration::ratio(3, 2)});
  for (std::size_t i = 0; i < 3; ++i)
    f.ex.spawn(serve(f, i));
  f.ex.spawn(kiss_server(f, 3, ntp::deny_code));
  event_log log{.adjust = {&f}, .events = {}, .client = nullptr, .servers = {}};
  client_t* client = nullptr;
  f.ex.spawn(run_events_client(f, 4, &log, &client));
  (void)f.run_until([] { return false; }, time::seconds(300));
  REQUIRE(client != nullptr);
  // Each source began from unused, and the first state change was to pending.
  for (std::size_t i = 0; i < 4; ++i) {
    bool first = true;
    for (const auto& e : log.events)
      if (e.association == i && e.what == ntp::association_event::kind::state && first) {
        CHECK(e.from == ntp::source_state::unused);
        CHECK(e.to == ntp::source_state::pending);
        first = false;
      }
    CHECK(!first);
  }
  // The DENY server: one kiss, then refused, and never a state past it.
  unsigned kisses = 0, refused = 0, selected = 0;
  for (std::size_t k = 0; k < log.events.size(); ++k) {
    const auto& e = log.events[k];
    if (e.what == ntp::association_event::kind::kiss) {
      ++kisses;
      CHECK_EQ(e.association, 3u);
      CHECK_EQ(e.kiss_code, ntp::deny_code);
      CHECK(log.servers[k] == fixture::server_ep(3));
    } else if (e.to == ntp::source_state::refused) {
      ++refused;
      CHECK_EQ(e.association, 3u);
    } else if (e.to == ntp::source_state::selected) {
      ++selected;
      CHECK(e.association < 3u);
    }
    CHECK(!(e.what == ntp::association_event::kind::state && e.from == e.to));
  }
  CHECK_EQ(kisses, 1u);
  CHECK_EQ(refused, 1u);
  CHECK(selected >= 1u);
  CHECK(client->state_of(3) == ntp::source_state::refused);
  // A server removed is reported to unused at the next request or reply.
  const std::size_t heard = log.events.size();
  client->remove_server(1);
  (void)f.run_until([&] { return log.events.size() > heard && log.events.back().association == 1; },
                    time::seconds(120));
  bool removed = false;
  for (std::size_t k = heard; k < log.events.size(); ++k)
    if (log.events[k].association == 1 && log.events[k].to == ntp::source_state::unused) {
      removed = true;
      CHECK(log.servers[k] == fixture::server_ep(1));
    }
  CHECK(removed);
  // Removing the system peer leaves none until the next selection.
  REQUIRE(client->state().has_system_peer());
  const std::size_t peer = client->state().system_peer();
  client->remove_server(peer);
  CHECK(!client->snapshot().system.system_peer.has_value());
  f.finish();
}

TEST_CASE("full client: a server added in a removed one's slot is reported from unused, even "
          "in the same state") {
  fixture f({time::microseconds(500), time::microseconds(200), 0.0, 0.0});
  event_log log{.adjust = {&f}, .events = {}, .client = nullptr, .servers = {}};
  client_t* client = nullptr;
  f.ex.spawn(run_events_client(f, 2, &log, &client)); // nobody answers: both stay pending
  REQUIRE(f.run_until([&] { return log.events.size() >= 2; }, time::seconds(10)));
  REQUIRE(client != nullptr);
  REQUIRE(client->state_of(0) == ntp::source_state::pending);
  const std::size_t heard = log.events.size();
  client->remove_server(0);
  const auto slot = client->add_server(fixture::server_ep(5));
  REQUIRE(slot.has_value());
  CHECK_EQ(*slot, 0u);
  (void)f.run_until([&] { return log.events.size() > heard; }, time::seconds(30));
  bool reported = false;
  for (std::size_t k = heard; k < log.events.size(); ++k)
    if (log.events[k].association == 0 && log.servers[k] == fixture::server_ep(5)) {
      CHECK(log.events[k].from == ntp::source_state::unused);
      CHECK(log.events[k].to == ntp::source_state::pending);
      reported = true;
    }
  CHECK(reported);
  f.finish();
}

TEST_CASE("full client: a server added while run waits for a long poll is polled at once") {
  fixture f({time::microseconds(500), time::duration::zero(), 0.0, 0.0});
  f.ecfg.min_poll = 10;
  f.ecfg.max_poll = 10;
  for (std::size_t i = 0; i < 2; ++i)
    f.sclocks.push_back({&f.w, tai(2026, 12, 11), duration::ratio(3, 2)});
  for (std::size_t i = 0; i < 2; ++i)
    f.ex.spawn(serve(f, i));
  adjust_log log{&f};
  ntp::full_client_end end{};
  client_t* c = nullptr;
  f.ex.spawn(run_client(f, 1, &log, &end, &c));
  // The burst is over; the next request is about 1024 s away.
  (void)f.run_until([] { return false; }, time::seconds(100));
  REQUIRE(c != nullptr);
  CHECK_EQ(f.sstats[1].requests, 0u);
  REQUIRE(c->add_server(fixture::server_ep(1)));
  CHECK(f.run_until([&] { return f.sstats[1].replies > 0; }, time::seconds(1)));
  f.finish();
}

namespace {
// A name's lookup result, as dns::located_set.
struct answer_set {
  std::size_t count = 0;
  time::instant expires{};
};

// A pool name whose lookups give scripted sets of the fixture's servers: answers[k] for
// the k-th lookup, the last one again after; or a failure for each while `fail`.
struct scripted_name {
  using endpoint = io::ipv4_endpoint;
  scripted_name(exec::executor* e, std::vector<std::vector<std::size_t>> sets,
                time::duration answer_ttl = time::seconds(150))
      : ex(e), answers(std::move(sets)), ttl(answer_ttl) {}
  exec::executor* ex;
  std::vector<std::vector<std::size_t>> answers;
  time::duration ttl;
  bool fail = false;
  std::vector<time::instant> asked;

  vtr::task<std::optional<answer_set>> resolve_all(std::span<endpoint> out, io::cancel_token) {
    asked.push_back(ex->now());
    if (fail || answers.empty())
      co_return std::nullopt;
    const auto& a = answers[std::min(asked.size() - 1, answers.size() - 1)];
    std::size_t n = 0;
    for (const std::size_t i : a)
      if (n < out.size())
        out[n++] = fixture::server_ep(i);
    co_return answer_set{n, ex->now() + ttl};
  }
};

using pool_t = ntp::pool<client_t, scripted_name, exec::executor>;

// What the pool's on_change heard.
struct change_log {
  std::vector<ntp::pool_event<io::ipv4_endpoint>> events;
};
void on_change(void* ctx, const ntp::pool_event<io::ipv4_endpoint>& e) noexcept {
  static_cast<change_log*>(ctx)->events.push_back(e);
}

task<void> drive(client_t& c, adjust_log* log, io::cancel_token stop) {
  (void)co_await c.run(&on_adjust, log, stop);
}

// A client and its pool over `name`, run on the fixture until it finishes.
struct pool_run {
  fixture& fix;
  sim::legacy::datagram_socket sock;
  client_t client;
  ntp::pool_stats stats;
  pool_t keeper;
  change_log changes;
  adjust_log adjust;
  pool_run(fixture& fx, scripted_name& name, const ntp::pool_config& cfg)
      : fix(fx), sock(*sim::legacy::datagram_socket::bind(
                     fx.net, {io::ipv4_address::from_octets(10, 0, 0, 2), 0})),
        client(sock, fx.ex, fx.cclock, leaps, fx.pool, fx.ecfg, fx.stats),
        keeper(client, name, fx.ex, cfg, stats), adjust{&fx} {
    fix.ex.spawn(drive(client, &adjust, fix.stop.token()));
    fix.ex.spawn(keeper.run(&on_change, &changes, fix.stop.token()));
  }
  ~pool_run() { fix.finish(); }
  [[nodiscard]] bool polls(std::size_t server) const {
    for (std::size_t i = 0; i < client_t::slots; ++i)
      if (client.state().used(i) && client.server(i) == fixture::server_ep(server))
        return true;
    return false;
  }
};

// Servers 0 to n-1 serving time 1.5 s ahead of the client's, bar those in `skip`.
void serve_all(fixture& f, std::size_t n, std::initializer_list<std::size_t> skip = {}) {
  for (std::size_t i = 0; i < n; ++i)
    f.sclocks.push_back({&f.w, tai(2026, 12, 11), duration::ratio(3, 2)});
  for (std::size_t i = 0; i < n; ++i)
    if (std::find(skip.begin(), skip.end(), i) == skip.end())
      f.ex.spawn(serve(f, i));
}
} // namespace

TEST_CASE("ntp pool: a duplicate address is polled once; a short answer runs with what it has") {
  fixture f({time::microseconds(500), time::microseconds(200), 0.0, 0.0});
  serve_all(f, 3);
  scripted_name name{&f.ex, {{0, 1}, {1, 2}}};
  pool_run r(f, name, {});
  (void)f.run_until([] { return false; }, time::seconds(1000));
  CHECK(r.polls(0));
  CHECK(r.polls(1));
  CHECK(r.polls(2));
  CHECK_EQ(r.client.servers(), 3u);
  CHECK_EQ(r.stats.added, 3u);
  CHECK(r.stats.duplicates >= 2u); // 1 in the second answer, 1 and 2 in the later ones
  CHECK(r.stats.short_answers >= 2u);
  // Asked again only once the answer's TTL ended.
  REQUIRE(name.asked.size() >= 2u);
  for (std::size_t k = 1; k < name.asked.size(); ++k)
    CHECK(name.asked[k] - name.asked[k - 1] >= name.ttl);
  CHECK(r.client.status().synchronized);
}

TEST_CASE("ntp pool: an answer longer than servers adds that many and no more") {
  fixture f({time::microseconds(500), time::microseconds(200), 0.0, 0.0});
  serve_all(f, 6);
  scripted_name name{&f.ex, {{0, 1, 2, 3, 4, 5}}};
  pool_run r(f, name, {}); // pool_config::servers: 4
  (void)f.run_until([] { return false; }, time::seconds(300));
  CHECK_EQ(r.client.servers(), 4u);
  CHECK_EQ(r.stats.added, 4u);
  CHECK(!r.polls(4));
  CHECK(!r.polls(5));
  CHECK_EQ(r.stats.short_answers, 0u);
}

TEST_CASE("ntp pool: an unreachable server is replaced and not taken again within hold_out") {
  fixture f({time::microseconds(500), time::microseconds(200), 0.0, 0.0});
  f.ecfg.min_poll = 4;
  serve_all(f, 5, {3}); // 3 never answers
  scripted_name name{&f.ex, {{0, 1, 2, 3}, {3, 4}}, time::seconds(60)};
  pool_run r(f, name, {});
  (void)f.run_until([] { return false; }, time::seconds(1200));
  CHECK(!r.polls(3));
  CHECK(r.polls(4));
  CHECK_EQ(r.client.servers(), 4u);
  CHECK_EQ(r.stats.replaced_unreachable, 1u);
  CHECK_EQ(r.stats.replaced_refused + r.stats.replaced_unselected, 0u);
  CHECK(r.stats.held_out >= 1u); // 3 in the second answer
  CHECK(r.keeper.replaced()[0].used);
  CHECK(r.keeper.replaced()[0].server == fixture::server_ep(3));
  CHECK(r.keeper.replaced()[0].why == ntp::replace_reason::unreachable);
  CHECK(!r.keeper.replaced()[1].used);
  // Its events: four added, one replaced, one added.
  CHECK_EQ(r.changes.events.size(), 6u);
  REQUIRE(r.changes.events.size() == 6u);
  CHECK(r.changes.events[4].what == ntp::pool_event<io::ipv4_endpoint>::kind::replaced);
  CHECK(r.changes.events[4].server == fixture::server_ep(3));
  CHECK(r.changes.events[5].server == fixture::server_ep(4));
  CHECK(r.client.status().synchronized);
}

TEST_CASE("ntp pool: a source ended by a DENY kiss is replaced") {
  fixture f({time::microseconds(500), time::microseconds(200), 0.0, 0.0});
  serve_all(f, 5, {3});
  f.ex.spawn(kiss_server(f, 3, ntp::deny_code));
  scripted_name name{&f.ex, {{0, 1, 2, 3}, {4}}, time::seconds(60)};
  pool_run r(f, name, {});
  (void)f.run_until([] { return false; }, time::seconds(300));
  CHECK(!r.polls(3));
  CHECK(r.polls(4));
  CHECK_EQ(r.stats.replaced_refused, 1u);
  CHECK_EQ(r.stats.replaced_unreachable + r.stats.replaced_unselected, 0u);
  CHECK(r.keeper.replaced()[0].why == ntp::replace_reason::refused);
  CHECK_EQ(f.sstats[4].requests > 0, true);
}

TEST_CASE("ntp pool: four sources with one falseticker; the falseticker is replaced (loss)") {
  for (const std::uint64_t seed : {7u, 11u, 23u}) {
    fixture f({time::microseconds(500), time::microseconds(200), 0.05, 0.0}, seed);
    f.ecfg.min_poll = 4;
    serve_all(f, 5);
    f.sclocks[3].skew = duration::ratio(5, 2); // a second ahead of the others
    scripted_name name{&f.ex, {{0, 1, 2, 3}, {4}}, time::seconds(60)};
    pool_run r(f, name, {});
    (void)f.run_until([] { return false; }, time::seconds(1200));
    CHECK(!r.polls(3));
    CHECK(r.polls(4));
    CHECK_EQ(r.stats.replaced_unselected, 1u);
    CHECK_EQ(r.stats.replaced_unreachable + r.stats.replaced_refused, 0u);
    CHECK(r.keeper.replaced()[0].server == fixture::server_ep(3));
    CHECK(r.keeper.replaced()[0].why == ntp::replace_reason::unselected);
    // The clock follows the three that agree.
    const double err = clock_error(f) - 1.5;
    CHECK(err < 1e-3 && err > -1e-3);
  }
}

TEST_CASE("ntp pool: a failed lookup waits min_retry, doubling to max_retry") {
  fixture f;
  scripted_name name{&f.ex, {}};
  name.fail = true;
  pool_run r(f, name, {});
  (void)f.run_until([] { return false; }, time::seconds(4000));
  // At 0, 64, 192, 448, 960, 1984, 3008 s.
  CHECK_EQ(name.asked.size(), 7u);
  REQUIRE(name.asked.size() == 7u);
  const std::int64_t gaps[] = {64, 128, 256, 512, 1024, 1024};
  for (std::size_t k = 1; k < name.asked.size(); ++k)
    CHECK_EQ((name.asked[k] - name.asked[k - 1]).ns / 1'000'000'000, gaps[k - 1]);
  CHECK_EQ(r.stats.lookup_failures, 7u);
  CHECK_EQ(r.client.servers(), 0u);
}

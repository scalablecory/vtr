// The simulated twin of multiqueue-http: mq_http.hpp's per-core code (steered receive
// loop, inboxes with doorbells, the HTTP page, each core's own connection out) with one
// executor per core, driven in one thread with the simulator, so every interleaving is
// fixed by the seed. Four stacks share one MAC and address behind one simulated port; a
// distributor puts each frame on a random core's queue (a multiqueue device whose
// steering ignores flows: the worst case, where QEMU's tap is right after a flow's first
// frame), so most frames reach a core that does not own them. A client host fetches the
// page over many connections and listens for the cores' reports.
#include "mq_http.hpp"

#include <vtr/net/tcp_buffer_pools.hpp>
#include <vtr/net/testing/sim_network.hpp>

#include <coroutine>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::testing::addr;

namespace {
constexpr std::uint16_t max_cores = 4;
constexpr unsigned http_connections = mq_http::http_connections;
const io::mac_address guest_mac{{0x02, 0, 0, 0, 0, 2}};

// The doorbell posts the core's waiting inbox loop to that core's executor, as the
// inter-processor interrupt wakes the core's interrupt source on hardware.
struct sim_bell {
  exec::executor* ex = nullptr;
  exec::schedule_node node;
  bool rung = false, waiting = false;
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
    bool await_ready() noexcept {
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
    void await_resume() noexcept {}
  };
  // The token is not watched: the run ends by ringing every bell after canceling.
  awaiter wait(io::cancel_token) noexcept { return {this}; }
};
using core_state = mq_http::core_state<sim_bell>;

struct guest_core {
  explicit guest_core(sim::io_backend& b)
      : seg(b), feed(seg, {{2, 0, 0, 0, 0xfe, 0}}), queue(seg, guest_mac) {}
  sim::ethernet_segment seg; // the queue's own: the distributor's feed and the core's queue
  sim::packet_port feed, queue;
  fixed_buffer_pool<2048, 256> tx, rx;
  fixed_buffer_pool<16384, http_connections> conn_pool;
  fixed_buffer_pool<4096, mq_http::response_buffers> resp_pool;
  fixed_buffer_pool<2048, 4> misc;
  net::tcp_buffer_pools<> tcp{16384, 16384}; // the connections' buffers
  std::unique_ptr<exec::executor> ex;
  std::unique_ptr<net::protocol_stack<>> st;
  std::optional<net::legacy::tcp_listener> listener;
  core_state state;
  const http::server_config hcfg = mq_http::server_config();
  http::server_stats http_stats;
  std::unique_ptr<mq_http::hello> page;
};

struct core_list {
  std::vector<core_state*> p;
  core_state* operator[](std::size_t i) const noexcept { return p[i]; }
};

// The control's switch (run()'s on_owner_queues), read by the distributor.
bool owner_queues = false;
const net::flow_steering* owner_fs = nullptr;
// What distribute() caught: receives from the NIC that threw (each ends it), and frames a
// guest feed threw for (dropped).
unsigned distributor_failures = 0, feed_drops = 0;
task<void> distribute(sim::world& w, sim::packet_port& nic,
                      std::vector<std::unique_ptr<guest_core>>& g, buffer_pool& pool,
                      io::cancel_token t) {
  while (!t.requested()) {
    // The ports' failures throw (sim::packet_port): a failed receive ends the distributor, as
    // a code does; a feed that refuses or fails drops the frame.
    io::completion<std::size_t> c{std::unexpected(io::error::canceled), {}};
    try {
      c = co_await nic.receive(pool.try_acquire(), t);
    } catch (const vtr::failure&) {
      ++distributor_failures;
    }
    if (!c.status)
      co_return;
    auto k = static_cast<std::size_t>(w.random().below(g.size()));
    if (owner_queues) {
      const auto r = net::steer(*owner_fs, c.buffer.bytes());
      k = r.to == net::steer_to::owner ? r.core : k;
    }
    try {
      (void)g[k]->feed.try_transmit(std::move(c.buffer));
    } catch (const vtr::failure&) {
      ++feed_drops;
    }
  }
}

// What the client saw over every fetch: 503s answered in order (then retried after their
// Retry-After, as mq_http_test.py does), and responses cut off by an error (a reset).
struct client_counts {
  unsigned rejected = 0, broken = 0, finished = 0;
};

task<void> fetch_page(net::stack& st, exec::executor& ex, buffer_pool& pool, std::string* got,
                      client_counts* counts) {
  for (int attempt = 0; attempt < 10; ++attempt) {
    got->clear();
    auto s = co_await net::legacy::tcp_connect(st, {addr(2), mq_http::http_port});
    if (!s)
      co_return;
    constexpr std::string_view req = "GET / HTTP/1.1\r\nHost: vtr\r\nConnection: close\r\n\r\n";
    auto l = pool.try_acquire();
    l.clear();
    std::memcpy(l.append(static_cast<std::uint32_t>(req.size())).data(), req.data(), req.size());
    auto w = co_await io::write_all(*s, std::move(l));
    bool clean = false;
    for (; w.status;) {
      auto c = co_await s->read(pool.try_acquire());
      if (!c.status || *c.status == 0) {
        clean = c.status.has_value();
        break;
      }
      got->append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.bytes().size());
    }
    s->close();
    if (!clean) {
      ++counts->broken;
      co_return;
    }
    if (!got->starts_with("HTTP/1.1 503 "))
      co_return;
    ++counts->rejected; // Retry-After: 1
    if (!co_await ex.sleep_for(time::seconds(1)))
      co_return;
  }
}

task<void> fetch(net::stack& st, exec::executor& ex, buffer_pool& pool, std::string* got,
                 client_counts* counts) {
  co_await fetch_page(st, ex, pool, got, counts);
  ++counts->finished;
}

task<void> hear(net::legacy::tcp_stream s, buffer_pool& pool, unsigned (&heard)[max_cores]) {
  auto c = co_await s.read(pool.try_acquire());
  if (c.status && *c.status == 1) {
    const unsigned k = std::to_integer<unsigned>(c.buffer.bytes()[0]) - '0';
    if (k < max_cores)
      ++heard[k];
  }
  s.close(); // the core waits for this close
}

task<void> sink(net::stack& st, exec::executor& ex, buffer_pool& pool,
                unsigned (&heard)[max_cores]) {
  auto l = net::legacy::tcp_listen(st, mq_http::report_port);
  VTR_ASSERT(l.has_value());
  for (;;) {
    auto s = co_await l->accept();
    if (!s)
      co_return;
    ex.spawn(hear(std::move(*s), pool, heard));
  }
}

struct outcome {
  int answered = 0;
  unsigned heard[max_cores] = {}, reported = 0, serving = 0;
  std::uint64_t forwarded = 0, broadcast = 0, handed_in = 0, inbox_full = 0, no_buffer = 0,
                resets = 0, rejected = 0;
  client_counts client;
  bool done = false, drained = false;
};

// `on_owner_queues`: the control, each frame put on its owner's queue (as if the device
// steered as the stacks do), so nothing is handed on but address resolution. `cores`
// stacks share the address (at most max_cores).
outcome run(std::uint64_t seed, int connections, sim::link_config link = {},
            bool on_owner_queues = false, std::uint16_t cores = max_cores) {
  outcome out;
  fixed_buffer_pool<2048, 128> client_pool, dist_pool;
  net::testing::basic_sim_network<> n(seed, link, {.connections = 64});
  auto& client = n.add_host(1);
  sim::packet_port nic(n.seg, guest_mac);
  const net::flow_steering fs{.key = random::key{seed, ~seed}, .cores = cores};
  std::vector<std::unique_ptr<guest_core>> g;
  core_list list;
  io::cancel_source stop;
  for (std::uint16_t i = 0; i < cores; ++i) {
    g.push_back(std::make_unique<guest_core>(n.b));
    auto& c = *g.back();
    auto cfg =
        net::testing::sim_host::config(guest_mac, {addr(2), 24, {}}, seed * 16 + i, 16384, 16384);
    cfg.flow_share = static_cast<std::uint8_t>(i);
    cfg.flow_shares = static_cast<std::uint8_t>(cores);
    c.ex = std::make_unique<exec::executor>(time::clock_ref(n.clock));
    c.st = std::make_unique<net::protocol_stack<>>(cfg, net::stack_limits{},
                                                   time::clock_ref(n.clock), c.tx, c.tcp.pools());
    net::attach_device(*c.st, nic);
    auto l = net::legacy::tcp_listen(*c.st, mq_http::http_port);
    REQUIRE(l.has_value());
    c.listener.emplace(std::move(*l));
    c.state.index = i;
    c.state.bell.ex = c.ex.get();
    c.page = std::make_unique<mq_http::hello>(mq_http::hello{&c.state.served, i});
    list.p.push_back(&c.state);
  }
  owner_fs = &fs;
  owner_queues = on_owner_queues;
  n.ex.spawn(distribute(n.w, nic, g, dist_pool, stop.token()));
  for (std::uint16_t i = 0; i < cores; ++i) {
    auto& c = *g[i];
    auto& ex = *c.ex;
    ex.spawn(net::steered_receive_loop(*c.st, c.queue, c.rx, fs, i,
                                       mq_http::to_inbox<core_list>{&list}, c.state.steering,
                                       stop.token()));
    ex.spawn(mq_http::inbox_loop(*c.st, ex, c.rx, c.state, stop.token()));
    ex.spawn(http::serve(*c.listener, ex, ex, c.conn_pool, c.resp_pool, *c.page, c.hcfg,
                         c.http_stats, http_connections, stop.token()));
    ex.spawn(mq_http::report_in(*c.st, ex, c.misc, {addr(1), mq_http::report_port}, i,
                                &c.state.reported, stop.token()));
  }
  n.ex.spawn(sink(client.net, n.ex, client_pool, out.heard));
  std::vector<std::string> got(static_cast<std::size_t>(connections));
  for (auto& s : got)
    n.ex.spawn(fetch(client.net, n.ex, client_pool, &s, &out.client));

  auto run_until = [&](auto done, time::duration limit) {
    const time::instant end = n.w.now() + limit;
    while (!done()) {
      bool again = n.pass();
      for (auto& c : g)
        again |= exec::turn(*c->ex, *c->st);
      again |= n.ex.has_ready();
      for (auto& c : g)
        again |= c->ex->has_ready(); // a core may have rung one that had its turn
      if (again || done())
        continue;
      time::instant d = n.deadline();
      for (auto& c : g)
        d = std::min({d, c->ex->next_timer(), c->st->next_deadline()});
      if ((d == time::instant::max() && n.w.pending_events() == 0) ||
          std::min(d, n.w.next_event()) > end)
        return false;
      n.w.wait(d);
    }
    return true;
  };
  auto all_done = [&] {
    int answered = 0;
    for (auto& s : got)
      answered += s.find("\r\n\r\nhello from core ") != std::string::npos ? 1 : 0;
    out.answered = answered;
    unsigned reported = 0;
    for (auto& c : g)
      reported += c->state.reported ? 1 : 0;
    // Every fetch answered, or every fetch over (some cut off) once the cores reported.
    return (answered == static_cast<int>(got.size()) ||
            out.client.finished == static_cast<unsigned>(got.size())) &&
           reported == cores;
  };
  out.done = run_until(all_done, time::seconds(120));
  for (auto& c : g) {
    const auto& s = c->state;
    out.reported += s.reported ? 1 : 0;
    out.serving += s.served > 0 ? 1 : 0;
    out.forwarded += s.steering.forwarded;
    out.broadcast += s.steering.broadcast;
    out.handed_in += s.handed_in;
    out.inbox_full += s.inbox_full.load();
    out.no_buffer += s.no_buffer;
    out.resets += c->st->stats().tcp_resets_sent;
    out.rejected += c->http_stats.rejected_connections;
  }
  // Stop: cancel, ring every inbox loop awake, and run until every core's tasks are done.
  stop.request_cancel();
  for (auto& c : g)
    c->state.bell.ring();
  out.drained = run_until(
      [&] {
        for (auto& c : g)
          if (c->ex->stats().live_tasks != 0)
            return false;
        return true;
      },
      time::seconds(120));
  return out;
}

void report(const char* what, const outcome& o) {
  std::printf(
      "%s: %d answered, heard %u %u %u %u, %u serving, forwarded %llu, handed in "
      "%llu, inbox full %llu, resets %llu, rejected %llu (client: %u 503s, %u cut off)\n",
      what, o.answered, o.heard[0], o.heard[1], o.heard[2], o.heard[3], o.serving,
      static_cast<unsigned long long>(o.forwarded), static_cast<unsigned long long>(o.handed_in),
      static_cast<unsigned long long>(o.inbox_full), static_cast<unsigned long long>(o.resets),
      static_cast<unsigned long long>(o.rejected), o.client.rejected, o.client.broken);
}
} // namespace

TEST_CASE("mq-http sim: four cores on one address serve the page and connect out, frames on "
          "random queues") {
  for (std::uint64_t seed : {1, 2, 3}) {
    const auto o = run(seed, 40);
    report("random queues", o);
    CHECK(o.done);
    CHECK_EQ(o.answered, 40);
    CHECK_EQ(o.reported, 4u);
    for (unsigned h : o.heard)
      CHECK_EQ(h, 1u);
    CHECK_EQ(o.serving, 4u);
    CHECK(o.forwarded > 100u);
    // Every frame handed on went into its stack: each owner's, and each copy for every core.
    CHECK_EQ(o.handed_in, o.forwarded + o.broadcast * (max_cores - 1));
    CHECK_EQ(o.inbox_full, 0u);
    CHECK_EQ(o.no_buffer, 0u);
    CHECK_EQ(o.resets, 0u);
    CHECK(o.drained);
  }
}

TEST_CASE("mq-http sim: the same over a lossy, reordering link") {
  sim::link_config link;
  link.loss = 0.02;
  link.jitter = time::microseconds(300);
  for (std::uint64_t seed : {7, 8}) {
    const auto o = run(seed, 24, link);
    report("lossy", o);
    CHECK(o.done);
    CHECK_EQ(o.answered, 24);
    CHECK_EQ(o.reported, 4u);
    CHECK(o.drained);
    // Over loss the stacks reset what they should (a FIN retransmitted to a connection
    // the client already reset, for one): the control, with every frame on its owner's
    // queue, sends exactly as many, so handing frames on added none.
    const auto control = run(seed, 24, link, true);
    report("lossy, owner queues", control);
    CHECK(control.done);
    CHECK_EQ(control.forwarded, 0u);
    CHECK_EQ(o.resets, control.resets);
  }
}

// mq_http_uefi_more_pairs (two cores) failed about one run in six: the host's 32 fetches
// at once, spread by the flow hash over two cores of 16 connections each, put more than
// 16 on one core now and then. The connection over the limit got its 503 (90 bytes), and
// the accept loop's close, with the request already received and unread, reset it (RFC
// 9293 3.10.4): the host read 90 bytes and then ECONNRESET. (Here, with every served
// connection still writing, the response pool, one buffer per served connection, had
// none for the 503 either, and the reset came with no 503 at all.) Over the limit, each
// core now closes gracefully (server_config::lingering_rejections, mq_http::server_config)
// with a response buffer of its own (mq_http::response_buffers): the 503, FIN, the
// request drained; the client retries after Retry-After and every fetch is answered,
// with no reset from any core.
TEST_CASE("mq-http sim: two cores, more fetches at once than they serve: 503s, no reset") {
  for (std::uint64_t seed : {11, 12}) {
    const auto o = run(seed, 48, {}, false, 2);
    report("two cores, 48 at once", o);
    CHECK(o.done);
    CHECK(o.rejected > 0u); // the case is exercised: some core was over its limit
    CHECK_EQ(o.client.rejected, static_cast<unsigned>(o.rejected));
    CHECK_EQ(o.client.broken, 0u);
    CHECK_EQ(o.answered, 48);
    CHECK_EQ(o.reported, 2u);
    CHECK_EQ(o.resets, 0u);
    CHECK(o.drained);
  }
  // Over a reordering link, as the lossy case: the stacks may reset a segment that
  // arrives after its connection is gone (a reordered ACK behind the FIN), and the
  // control, with every frame on its owner's queue, sends exactly as many.
  sim::link_config jittery;
  jittery.jitter = time::microseconds(50);
  for (std::uint64_t seed : {13, 15}) {
    const auto o = run(seed, 48, jittery, false, 2);
    report("two cores, 48 at once, reordering", o);
    const auto control = run(seed, 48, jittery, true, 2);
    report("the same, owner queues", control);
    CHECK(o.done);
    CHECK(o.rejected > 0u);
    CHECK_EQ(o.client.rejected, static_cast<unsigned>(o.rejected));
    CHECK_EQ(o.client.broken, 0u);
    CHECK_EQ(o.answered, 48);
    CHECK(o.drained);
    CHECK(control.done);
    CHECK_EQ(control.client.broken, 0u);
    CHECK_EQ(o.resets, control.resets);
  }
}

namespace {
struct fixed_clock {
  time::instant now() const noexcept { return time::instant{1'000'000'000}; }
};
std::vector<std::byte> frame_of(std::size_t n) {
  std::vector<std::byte> f(n);
  for (std::size_t i = 0; i < n; ++i)
    f[i] = std::byte(static_cast<unsigned char>(i));
  return f;
}
} // namespace

// Review P9D-8: a frame longer than an inbox cell (a host MTU above 1500 delivers up to
// 2036 bytes through 2 KiB mergeable buffers) is dropped and counted, never copied past
// the cell.
TEST_CASE("mq-http sim: a frame longer than an inbox cell is counted, not handed on") {
  auto st = std::make_unique<core_state>();
  core_list list;
  list.p.push_back(st.get());
  const mq_http::to_inbox<core_list> forward{&list};
  forward(0, frame_of(mq_http::max_frame + 1), true);
  CHECK(st->inbox.empty());
  CHECK_EQ(st->inbox_full.load(), 1u);
  // The longest that fits goes in whole.
  const auto f = frame_of(mq_http::max_frame);
  forward(0, f, true);
  std::size_t got = 0;
  st->inbox.drain([&](mq_http::handed_frame&& h) noexcept {
    got = h.length;
    CHECK(h.l4_checksum_ok);
    CHECK(std::memcmp(h.bytes, f.data(), f.size()) == 0);
  });
  CHECK_EQ(got, mq_http::max_frame);
  CHECK_EQ(st->inbox_full.load(), 1u);
}

namespace {
// Other cores that keep the inbox full: each frame the owner takes, another arrives (one
// thread stands in for them by pushing from input()).
struct flooded_stack {
  core_state* c = nullptr;
  unsigned taken = 0, limit = 2000;
  void input(lease, bool) noexcept {
    if (++taken < limit)
      (void)c->inbox.try_push_with([](mq_http::handed_frame& f) noexcept { f.length = 60; });
  }
};
task<void> witness(const flooded_stack& s, unsigned* seen_at) {
  *seen_at = s.taken;
  co_return;
}
} // namespace

// Review P9R-7: the inbox loop yields after each batch, so a core whose inbox other cores
// keep full still runs its own receive loop, server and timers.
TEST_CASE("mq-http sim: an inbox kept full does not starve the core's other tasks") {
  fixed_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  auto c = std::make_unique<core_state>();
  c->bell.ex = &ex;
  fixed_buffer_pool<2048, 4> rx;
  flooded_stack st{c.get()};
  REQUIRE(c->inbox.try_push_with([](mq_http::handed_frame& f) noexcept { f.length = 60; }));
  io::cancel_source stop;
  unsigned seen_at = 0;
  ex.spawn(mq_http::inbox_loop(st, ex, rx, *c, stop.token()));
  ex.spawn(witness(st, &seen_at));
  for (int i = 0; i < 1000 && ex.stats().live_tasks > 1; ++i)
    ex.run_ready(4);
  CHECK(seen_at > 0u);
  CHECK(seen_at <= mq_http::inbox_batch); // it ran after the first batch, not the flood
  // Drain the flood, then stop the loop (it sleeps on the bell once the inbox is empty).
  for (int i = 0; i < 1000 && st.taken < st.limit; ++i)
    ex.run_ready(4);
  CHECK_EQ(st.taken, st.limit);
  CHECK_EQ(c->handed_in, st.limit);
  stop.request_cancel();
  c->bell.ring();
  for (int i = 0; i < 100 && ex.stats().live_tasks != 0; ++i)
    ex.run_ready(4);
  CHECK_EQ(ex.stats().live_tasks, 0u);
}

TEST_CASE("mq-http sim: a failed feed drops the frame, a failed NIC ends the distributor") {
  net::testing::basic_sim_network<> n(11);
  sim::packet_port nic(n.seg, guest_mac);
  sim::packet_port sender(n.seg, {{0x02, 0, 0, 0, 0, 9}});
  std::vector<std::unique_ptr<guest_core>> g;
  g.push_back(std::make_unique<guest_core>(n.b));
  fixed_buffer_pool<2048, 8> pool, out;
  io::cancel_source stop;
  distributor_failures = feed_drops = 0;
  owner_queues = false;
  n.ex.spawn(distribute(n.w, nic, g, pool, stop.token()));
  g[0]->feed.fail();
  lease frame = out.try_acquire();
  auto bytes = frame.append(60);
  for (std::size_t i = 0; i < bytes.size(); ++i) // to the guest's MAC, the rest zero
    bytes[i] = std::byte{i < guest_mac.bytes.size() ? guest_mac.bytes[i] : std::uint8_t{0}};
  REQUIRE(sender.try_transmit(std::move(frame)).has_value());
  CHECK(n.run_until([] { return feed_drops == 1; }, time::seconds(1)));
  CHECK_EQ(n.ex.stats().live_tasks, 1u); // a dropped frame does not end it
  nic.fail();
  CHECK(n.run_until([&] { return n.ex.stats().live_tasks == 0; }, time::seconds(1)));
  CHECK_EQ(distributor_failures, 1u);
  CHECK_EQ(pool.available(), 8u); // the leases came back: the frame's and the receive's
}

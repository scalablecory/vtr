// A multicore composition (decision 0029, hosted): one executor per selected CPU, each on a
// pinned thread with its own io_uring ring and its own SO_REUSEPORT listener on the shared
// port, so connections stay on the core that accepted them. Cores talk only by message:
// an mpsc_ring inbox per core, a doorbell (eventfd read on the owner's ring) to wake it,
// and a wake_flag so a producer rings only when the consumer is about to sleep.
//
//   multicore_http [--cores N] [--port P]   serve (on P, or an ephemeral port, printed) with
//                                           at most N executors until killed
//   multicore_http --self-test              4 cores on an ephemeral port; 400 requests over
//                                           40 connections from 4 client threads; checks every
//                                           answer, that the per-core counts (sent to core 0
//                                           by message) add up, and that the doorbells rang
//
// Stop is a message too: a cancel_source belongs to one core, so no other thread may touch
// it. Each core then sends core 0 its final count and stops; core 0 stops once it has them
// all. The single-core profile links none of this (sync/rings.hpp and the doorbell are
// included here only; the M1 footprint gates forbid them).
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <latch>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/http/client.hpp>
#include <vtr/http/server.hpp>
#include <vtr/sync/rings.hpp>
#include <vtr/topology/linux.hpp>
#include <vtr/uring/doorbell.hpp>
#include <vtr/uring/net.hpp>

using namespace vtr;

namespace {

struct message {
  enum kind : std::uint8_t { stop, count } what = stop;
  std::uint16_t from = 0;
  std::uint64_t requests = 0;
};

struct hello {
  std::uint64_t* served;
  void operator()(const http::request&, http::response& rs) {
    ++*served;
    rs.write("hello from a core\n");
  }
};

// One core's state. Created on its own thread (the ring is single-issuer).
struct core {
  std::uint16_t index = 0;
  unsigned cpu = 0;
  bool pinned = false;
  // Cross-core: written by other cores.
  sync::mpsc_ring<message, 64> inbox;
  sync::wake_flag<> flag;
  uring::doorbell bell; // opened on the core's thread; ring() from anywhere
  std::atomic<bool> bell_ready{false};
  // Core-local. Not padded away from the cross-core fields: other cores write those only
  // when they send a message, and a line of its own for `served` and `rings_sent` measured
  // no difference (282,000 against 283,000 req/s at 2 executors, 2026-12-09, README).
  std::uint64_t served = 0;
  std::uint64_t totals = 0;                 // core 0: the counts received, its own included
  unsigned finals = 0;                      // core 0: final counts received
  std::uint64_t bell_failures = 0;          // doorbell waits that failed (backed off)
  std::atomic<std::uint64_t> rings_sent{0}; // doorbell rings aimed at this core
};

struct group {
  std::vector<std::unique_ptr<core>> cores;
  std::atomic<std::uint16_t> port{0};
  std::latch ready;
  // Teardown (decision 0029: stop producers, then free): a doorbell is closed only once no
  // one can ring it. A producer's ring comes after its push, so its consumer may drain the
  // message, stop and reach its close before the ring: every sender (each core with its
  // final count, the main thread with the stops) counts down here when its last send is
  // complete, and every core waits here before closing its doorbell.
  std::latch done_sending;
  std::atomic<std::uint64_t> total{0}; // set by core 0 when it has every final count
  explicit group(std::size_t n)
      : ready(static_cast<std::ptrdiff_t>(n)), done_sending(static_cast<std::ptrdiff_t>(n + 1)) {}
};

// Sends `m` to core `to` from any thread: into its inbox, ringing it if it sleeps. The inbox
// is bounded; a full one is retried after a yield (these messages are few: stop and counts).
void send(group& g, std::size_t to, message m) {
  core& c = *g.cores[to];
  while (!c.inbox.try_push(m))
    std::this_thread::yield();
  if (c.flag.should_ring()) {
    c.rings_sent.fetch_add(1, std::memory_order_relaxed);
    c.bell.ring();
  }
}

// The core's message loop: drain, or announce sleep, look again, and wait for the doorbell.
// Returns when the core is to stop (and, on core 0, when every core's final count is in).
task<void> pump(group& g, core& c, exec::executor& ex, io::cancel_source& local_stop) {
  bool stopping = false;
  for (;;) {
    auto take = [&](message&& m) noexcept {
      if (m.what == message::stop) {
        stopping = true;
      } else {
        c.totals += m.requests;
        ++c.finals;
      }
    };
    std::size_t n = c.inbox.drain(take);
    if (stopping && c.index != 0) {
      local_stop.request_cancel();
      co_return;
    }
    if (stopping && c.index == 0 && c.finals == g.cores.size() - 1) {
      g.total.store(c.totals + c.served, std::memory_order_release);
      local_stop.request_cancel();
      co_return;
    }
    if (n)
      continue;
    c.flag.prepare_sleep();
    if (c.inbox.drain(take) == 0) {
      // A wait that fails at once (the ring's slot table full, say) must not turn this
      // loop into a spin that starves the core: back off 1 ms (the flag stays "sleeping",
      // so producers still ring, and the next wait takes those rings); a backoff that
      // cannot be timed (the timer heap full) yields instead, so the core's connections
      // run and can release what was exhausted. Both are counted.
      auto w = co_await c.bell.wait();
      if (!w.status && w.status.error() != io::error::canceled) {
        ++c.bell_failures;
        if (!co_await ex.sleep_for(time::milliseconds(1)))
          co_await ex.yield();
      }
    }
    c.flag.awake();
  }
}

// Connections a core serves at once; one more is answered 503 and closed. Each holds a
// connection buffer and, while it answers, a response buffer, so the pools match it (a
// pool smaller than the limit turned the connections past it into 503s that wrk counted
// as answers: research/benchmarks/m2.md). Each holds one ring operation and one timer at
// a time, inside the ring's and the executor's 512 (the rest: accept, doorbell, pump).
// 256 clients and room for 64 more: a connection closing after max_requests_per_connection
// lingers (counted active) until the client's FIN, and the client's replacement arrives
// meanwhile. At a limit of exactly 256 that replacement got a 503.
constexpr unsigned connections_per_core = 320;
constexpr std::size_t ring_ops = 512, executor_timers = 512;
static_assert(connections_per_core + 8 <= ring_ops && connections_per_core + 8 <= executor_timers);

// The core's server state, in run_core's frame: it outlives the drain of its connections.
struct core_server {
  fixed_buffer_pool<16384, connections_per_core> conn_pool;
  fixed_buffer_pool<4096, connections_per_core> resp_pool;
  hello h;
  http::server_config cfg;
  http::server_stats stats;
  io::cancel_source stop;
};

task<void> core_main(group& g, core& c, exec::executor& ex, uring::tcp_listener& l,
                     core_server& s) {
  ex.spawn(http::serve(l, ex, ex, s.conn_pool, s.resp_pool, s.h, s.cfg, s.stats,
                       connections_per_core, s.stop.token()));
  co_await pump(g, c, ex, s.stop);
  // Its final count to core 0 (core 0 has its own). Connections end on the stop and are
  // drained by run_core.
  if (c.index != 0)
    send(g, 0, {message::count, c.index, c.served});
  g.done_sending.count_down();
}

void run_core(group& g, core& c) {
  c.pinned = topology::linux_sysfs::pin_this_thread(c.cpu);
  uring::sized_ring<ring_ops> ring;
  if (!ring.init())
    std::abort();
  uring::monotonic_clock clock;
  exec::fixed_executor<executor_timers> ex{time::clock_ref(clock)};
  auto bell = uring::doorbell::open(ring);
  if (!bell)
    std::abort();
  c.bell = std::move(*bell);
  c.bell_ready.store(true, std::memory_order_release);
  // Core 0 picks the port (0: ephemeral), the others join it.
  if (c.index != 0)
    while (g.port.load(std::memory_order_acquire) == 0)
      std::this_thread::yield();
  uring::tcp_options o;
  o.reuse_port = true;
  auto l = uring::tcp_listener::listen(
      ring, {io::ipv4_address::from_octets(127, 0, 0, 1), g.port.load()}, connections_per_core, o);
  if (!l)
    std::abort();
  if (c.index == 0)
    g.port.store(l->local_endpoint().port(), std::memory_order_release);
  g.ready.count_down();
  auto s = std::make_unique<core_server>();
  s->h.served = &c.served;
  exec::run(ex, core_main(g, c, ex, *l, *s), ring);
  exec::drain(ex, ring);
  // No one can ring this core once every sender is done; then its doorbell closes here, on
  // its own thread, before its ring goes.
  g.done_sending.wait();
  c.bell = {};
}

// --- the self test's client, on the main thread ---------------------------------------------

using client_t = http::client<uring::tcp_stream, exec::executor>;

task<void> load(std::uint16_t port, uring::ring& ring, exec::executor& ex, int connections,
                int per_connection, int* ok) {
  fixed_buffer_pool<16384, 4> pool; // this client thread's (the frame outlives every use)
  http::client_config cfg;
  http::client_stats stats;
  for (int i = 0; i < connections; ++i) {
    auto s = co_await uring::connect(ring, {io::ipv4_address::from_octets(127, 0, 0, 1), port});
    if (!s)
      co_return;
    client_t c(*s, ex, pool, cfg, stats);
    for (int k = 0; k < per_connection; ++k) {
      if (!c.begin("GET", "/", "localhost") || !co_await c.finish())
        co_return;
      auto h = co_await c.receive();
      if (!h || (*h)->status != 200)
        co_return;
      std::string body;
      for (;;) {
        auto p = co_await c.read();
        if (!p)
          co_return;
        if (p->empty())
          break;
        body.append(reinterpret_cast<const char*>(p->data()), p->size());
      }
      if (body == "hello from a core\n")
        ++*ok;
    }
    s->close();
  }
}

} // namespace

int main(int argc, char** argv) {
  const bool self_test = argc == 2 && std::strcmp(argv[1], "--self-test") == 0;
  std::size_t want = self_test ? 4 : 64;
  std::uint16_t fixed_port = 0;
  for (int i = 1; i + 1 < argc; ++i) {
    if (std::strcmp(argv[i], "--cores") == 0)
      want = static_cast<std::size_t>(std::atoi(argv[i + 1]));
    else if (std::strcmp(argv[i], "--port") == 0)
      fixed_port = static_cast<std::uint16_t>(std::atoi(argv[i + 1]));
  }
  topology::machine m;
  (void)topology::linux_sysfs::discover(m);
  // The default placement: one executor per physical core (SMT siblings unused) of the node
  // of the first CPU this process may use, at most `want` (4 for the self test). Only CPUs
  // in its affinity are taken (`taskset`, a cpuset): pinning outside them took the CPUs a
  // benchmark had given its load generator (research/benchmarks/m2.md).
  // When more executors are asked for than that node has allowed physical cores, the
  // allowed SMT siblings follow (asked for 4 under `taskset -c 0-3` on a machine whose
  // siblings are 0,1 and 2,3, it runs 4, not 2).
  const topology::cpu_set usable = m.usable();
  const topology::cpu* first = m.find(usable.first());
  const unsigned node = first ? first->node : m.cpus[0].node;
  const auto chosen = m.one_per_core(node);
  const auto rest = m.node_cpus(node) & usable;
  std::vector<unsigned> cpus;
  for (const auto* pick : {&chosen, &rest})
    for (std::size_t i = 0; i < m.cpu_count && cpus.size() < want; ++i) {
      const unsigned id = m.cpus[i].id;
      if (pick->contains(id) && std::find(cpus.begin(), cpus.end(), id) == cpus.end())
        cpus.push_back(id);
    }
  if (cpus.empty())
    cpus.push_back(0);
  group g(cpus.size());
  g.port.store(fixed_port); // 0: core 0 picks an ephemeral one
  for (std::size_t i = 0; i < cpus.size(); ++i) {
    g.cores.push_back(std::make_unique<core>());
    g.cores.back()->index = static_cast<std::uint16_t>(i);
    g.cores.back()->cpu = cpus[i];
  }
  std::vector<std::thread> threads;
  for (auto& c : g.cores)
    threads.emplace_back([&g, &c] { run_core(g, *c); });
  g.ready.wait();
  for (auto& c : g.cores)
    while (!c->bell_ready.load(std::memory_order_acquire))
      std::this_thread::yield();
  const std::uint16_t port = g.port.load();
  std::printf("%zu cores on port %u\n", g.cores.size(), static_cast<unsigned>(port));
  std::fflush(stdout);

  int result = 0;
  if (self_test) {
    // Four client threads at once, each with its own ring: 10 connections of 10 requests.
    std::atomic<int> answered{0};
    std::vector<std::thread> clients;
    for (int t = 0; t < 4; ++t)
      clients.emplace_back([port, &answered] {
        uring::sized_ring<> ring;
        if (!ring.init())
          return;
        uring::monotonic_clock clock;
        exec::fixed_executor<16> ex{time::clock_ref(clock)};
        int mine = 0;
        exec::run(ex, load(port, ring, ex, 10, 10, &mine), ring);
        exec::drain(ex, ring);
        answered += mine;
      });
    for (auto& t : clients)
      t.join();
    const int ok = answered.load();
    // Stop every core by message; core 0 last, so the others' final counts reach it.
    for (std::size_t i = g.cores.size(); i-- > 0;)
      send(g, i, {message::stop, 0, 0});
    g.done_sending.count_down();
    for (auto& t : threads)
      t.join();
    unsigned serving = 0;
    std::uint64_t rings = 0;
    for (auto& c : g.cores) {
      serving += c->served > 0 ? 1 : 0;
      rings += c->rings_sent.load();
      std::printf("core %u (cpu %u%s): %llu requests\n", static_cast<unsigned>(c->index), c->cpu,
                  c->pinned ? "" : ", not pinned", static_cast<unsigned long long>(c->served));
    }
    const auto total = g.total.load();
    std::printf("%d answers, total by message %llu, %u cores served, %llu doorbell rings\n", ok,
                static_cast<unsigned long long>(total), serving,
                static_cast<unsigned long long>(rings));
    result =
        ok == 400 && total == 400 && (g.cores.size() == 1 || serving >= 2) && rings >= 1 ? 0 : 1;
  } else {
    for (auto& t : threads)
      t.join();
  }
  return result;
}

// The multicore-http composition's per-core protocol, generic over the doorbell, the
// listener, the connector and the group: the hosted program (main.cpp: threads, io_uring,
// eventfd doorbells, SO_REUSEPORT) and its simulated twin (sim.cpp: per-core executors
// driven in one thread over the native stack) run this code.
//
// A Group has `cores` (indexable, each element dereferencing to a core<Bell>), `total` (an
// atomic the last count lands in), `inbox_full()` (called while a send finds the inbox
// full) and `sent_last()` (called by each core once its last send is complete).
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/http/client.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sync/rings.hpp>
#include <vtr/time/time.hpp>

namespace multicore_app {

struct message {
  enum kind : std::uint8_t { stop, count } what = stop;
  std::uint16_t from = 0;
  std::uint64_t requests = 0;
};

inline constexpr std::string_view greeting = "hello from a core\n";

struct hello {
  std::uint64_t* served;
  void operator()(const vtr::http::request&, vtr::http::response& rs) {
    ++*served;
    rs.write(greeting);
  }
};

// One core's state. `Bell` has ring() (from any core) and wait() (an awaitable whose
// result has `status`, an io::result), used only by the owning core.
template <class Bell>
struct core {
  std::uint16_t index = 0;
  // Cross-core: written by other cores.
  vtr::sync::mpsc_ring<message, 64> inbox;
  vtr::sync::wake_flag<> flag;
  Bell bell;
  // Core-local. Not padded away from the cross-core fields: other cores write those only
  // when they send a message, and a line of its own for `served` and `rings_sent` measured
  // no difference (282,000 against 283,000 req/s at 2 executors, 2026-12-09, README).
  std::uint64_t served = 0;
  std::uint64_t totals = 0;                 // core 0: the counts received, its own included
  unsigned finals = 0;                      // core 0: final counts received
  std::uint64_t bell_failures = 0;          // doorbell waits that failed (backed off)
  std::atomic<std::uint64_t> rings_sent{0}; // doorbell rings aimed at this core
};

// Sends `m` to core `to` from any core: into its inbox, ringing it if it sleeps. The inbox
// is bounded; a full one calls g.inbox_full() and retries (these messages are few: stop
// and counts).
template <class Group>
void send(Group& g, std::size_t to, message m) {
  auto& c = *g.cores[to];
  while (!c.inbox.try_push(m))
    g.inbox_full();
  if (c.flag.should_ring()) {
    c.rings_sent.fetch_add(1, std::memory_order_relaxed);
    c.bell.ring();
  }
}

// The core's message loop: drain, or announce sleep, look again, and wait for the doorbell.
// Returns when the core is to stop (and, on core 0, when every core's final count is in).
template <class Group, class Core, class Executor>
vtr::task<void> pump(Group& g, Core& c, Executor& ex, vtr::io::cancel_source& local_stop) {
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
      // so producers still ring, and the next wait takes those rings). Arming the
      // backoff's timer cannot fail (decision 0093), so the core's connections run
      // meanwhile and can release what was exhausted. Failures are counted.
      auto w = co_await c.bell.wait();
      if (!w.status && w.status.error() != vtr::io::error::canceled) {
        ++c.bell_failures;
        (void)co_await ex.sleep_for(vtr::time::milliseconds(1)); // succeeds: no token
      }
    }
    c.flag.awake();
  }
}

// The core's server state, in the core's frame: it outlives the drain of its connections.
// Each connection holds a connection buffer and, while it answers, a response buffer, so
// the connection limit bounds the pools, which take slabs from the system pages as the core
// uses them (decision 0113 item 7).
template <unsigned Connections>
struct core_server {
  vtr::paged_buffer_pool<> conn_pool{16384};
  vtr::paged_buffer_pool<> resp_pool{4096};
  hello h;
  vtr::http::server_config cfg;
  vtr::http::server_stats stats;
  vtr::io::cancel_source stop;
  // The core's request arenas' memory (decision 0114: one per core), pages from the heap.
  vtr::alloc::arena_memory arena_pages{};
};

template <class Group, class Core, class Executor, class Listener, unsigned Connections>
vtr::task<void> core_main(Group& g, Core& c, Executor& ex, Listener& l,
                          core_server<Connections>& s) {
  ex.spawn(vtr::http::serve(l, ex, ex, s.conn_pool, s.resp_pool, s.h, s.cfg, s.stats, Connections,
                            s.stop.token(), vtr::default_frames, s.arena_pages));
  co_await pump(g, c, ex, s.stop);
  // Its final count to core 0 (core 0 has its own). Connections end on the stop and are
  // drained by the caller.
  if (c.index != 0)
    send(g, 0, {message::count, c.index, c.served});
  g.sent_last();
}

// The self test's load: `connections` connections to `to` one after another, each with
// `per_connection` GETs; *ok counts the right answers. `connect(to)` is awaitable and
// returns an io::result of `Connector::stream_type`.
template <class Connector, class Timers>
vtr::task<void> load(Connector connect, Timers& ex, vtr::io::ipv4_endpoint to, int connections,
                     int per_connection, int* ok) {
  vtr::paged_buffer_pool<> pool{16384}; // this client's (the frame outlives every use)
  vtr::http::client_config cfg;
  vtr::http::client_stats stats;
  vtr::alloc::arena_memory heap{}; // the responses' arenas: pages from the heap
  for (int i = 0; i < connections; ++i) {
    auto s = co_await connect(to);
    if (!s)
      co_return;
    vtr::http::client<typename Connector::stream_type, Timers> c(*s, ex, pool, cfg, stats);
    for (int k = 0; k < per_connection; ++k) {
      if (!c.begin("GET", "/", "localhost") || !co_await c.finish())
        co_return;
      // The response's head: an arena of its own, given back once it is read.
      vtr::alloc::arena arena(heap);
      auto h = co_await c.receive(arena);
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
      if (body == greeting)
        ++*ok;
    }
    s->close();
  }
}

} // namespace multicore_app

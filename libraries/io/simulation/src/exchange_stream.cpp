#include <vtr/sim/exchange_stream.hpp>

#include <algorithm>
#include <coroutine>
#include <cstring>
#include <deque>

namespace vtr::sim::detail {

using vtr::time::duration;
using vtr::time::instant;

// One end's state, owned by the backend (io_backend::make), so the events scheduled for it
// outlive the exchange_stream handle.
struct exchange_end final : endpoint {
  world* sim = nullptr; // the backend's world: events, randomness, the trace
  exchange_end* peer = nullptr;
  vtr::buffer_pool* source = nullptr; // receive buffers come from it
  exchange_config cfg;
  std::deque<vtr::lease> rx;        // received buffers, oldest first
  io::lease_read* reader = nullptr; // the outstanding read while it waits for rx
  instant reader_since{};           // when it began to wait
  mutable io::write_list writes;    // pending writes, in the order issued (front() is not const)
  instant last_arrival{};           // keeps this end's arrivals at the peer in order
  exchange_stats stats;
  std::uint64_t tag = 0;
  bool eof = false;           // the peer's output ended after what is in rx
  bool reset = false;         // the peer reset: reads fail once rx is empty
  bool closed = false;        // closed locally: operations end with closed
  bool write_shut = false;    // a shutdown write was issued: later writes end with closed
  bool output_broken = false; // a write was canceled partway: later writes are aborted

  // When a write issued now arrives: a latency on, never before an earlier one.
  instant arrival() noexcept {
    last_arrival = std::max(sim->now() + cfg.latency, last_arrival);
    return last_arrival;
  }

  void list_waits(std::string& out) const override {
    const std::string stream = " on exchange stream " + std::to_string(tag);
    if (reader != nullptr)
      append_wait(out, "read" + stream, reader_since);
    if (writes.empty())
      return;
    // The first write only: the others wait for it. What has arrived waits for the peer.
    const instant arrives{static_cast<std::int64_t>(writes.front().stream_word)};
    if (arrives <= sim->now())
      append_wait(out, "write" + stream + ", which the peer does not read", arrives);
  }
};

namespace {

void transmit(exchange_end& e);

// Resumes `waiter` from an event of its own: for an operation ended inside a call (issue,
// cancel, close), which must not resume a coroutine.
void resume_later(exchange_end& e, std::coroutine_handle<> waiter) {
  if (waiter)
    e.sim->after(duration::zero(), [waiter] { waiter.resume(); });
}

// Lets the peer's writes go on: a read freed room in this end's queue.
void unblock_peer(exchange_end& e) {
  exchange_end* peer = e.peer;
  if (!peer->writes.empty())
    e.sim->after(duration::zero(), [peer] { transmit(*peer); });
}

// Hands the waiting read what it waits for, if anything has come.
void serve_reader(exchange_end& e) {
  io::lease_read* op = e.reader;
  if (op == nullptr)
    return;
  std::coroutine_handle<> waiter;
  if (!e.rx.empty()) {
    waiter = op->deliver(std::move(e.rx.front()));
    e.rx.pop_front();
    unblock_peer(e);
  } else if (e.reset) {
    waiter = op->end(io::error::connection_reset);
  } else if (e.eof) {
    waiter = op->deliver({});
  } else {
    return;
  }
  e.reader = nullptr;
  if (waiter)
    waiter.resume();
}

// Ends every pending write of `e` with `code`, resuming their coroutines later.
void fail_writes(exchange_end& e, io::error code) {
  while (io::lent_write* op = e.writes.pop_front())
    resume_later(e, op->end(code));
}

// Copies the writes that have arrived into the peer's receive buffers, in order, and
// completes each once all of it was copied. Runs only in events, so it may resume.
void transmit(exchange_end& e) {
  while (!e.writes.empty()) {
    io::lent_write& op = e.writes.front();
    if (instant{static_cast<std::int64_t>(op.stream_word)} > e.sim->now())
      return; // its own event comes
    exchange_end& peer = *e.peer;
    while (op.linked() && op.taken < op.bytes().size()) {
      if (peer.closed) {
        fail_writes(e, io::error::connection_reset);
        return;
      }
      if (peer.rx.size() >= peer.cfg.receive_buffers) {
        ++e.stats.queue_full; // the peer's next read schedules transmit again
        return;
      }
      vtr::lease buffer = peer.source->try_acquire(peer.cfg.headroom);
      if (buffer.empty()) {
        ++e.stats.no_buffer;
        e.sim->after(e.cfg.latency, [&e] { transmit(e); });
        return;
      }
      std::size_t size = std::min<std::size_t>(op.bytes().size() - op.taken, buffer.tailroom());
      if (e.cfg.max_chunk != 0)
        size = std::min<std::size_t>(size, 1 + e.sim->random().below(e.cfg.max_chunk));
      std::memcpy(buffer.append(static_cast<std::uint32_t>(size)).data(),
                  op.bytes().data() + op.taken, size);
      op.taken += size;
      peer.rx.push_back(std::move(buffer));
      ++peer.stats.buffers_received;
      e.sim->trace("exchange.deliver", peer.tag, size);
      serve_reader(peer); // may close either end or cancel `op`: it is then not linked
    }
    if (!op.linked())
      continue;
    io::write_list::erase(op);
    e.sim->trace("exchange.write", e.tag, op.bytes().size());
    const bool shuts = op.mode().ends();
    // Ended before the reader runs: its coroutine may drop the write (one nobody awaits).
    const std::coroutine_handle<> waiter = op.end(io::error{});
    if (shuts) {
      peer.eof = true;
      serve_reader(peer);
    }
    if (waiter)
      waiter.resume();
  }
}

} // namespace

std::pair<exchange_end*, exchange_end*> make_exchange_ends(io_backend& backend,
                                                           vtr::buffer_pool& first_pool,
                                                           vtr::buffer_pool& second_pool,
                                                           exchange_config cfg) {
  VTR_ASSERT(cfg.valid());
  VTR_ASSERT(cfg.headroom < first_pool.buffer_size() && cfg.headroom < second_pool.buffer_size());
  auto* x = backend.make<exchange_end>();
  auto* y = backend.make<exchange_end>();
  x->sim = y->sim = &backend.w();
  x->peer = y;
  y->peer = x;
  x->source = &first_pool;
  y->source = &second_pool;
  x->cfg = y->cfg = cfg;
  x->tag = backend.next_tag();
  y->tag = backend.next_tag();
  return {x, y};
}

vtr::buffer_pool& exchange_buffers(exchange_end& e) noexcept { return *e.source; }

exchange_stats exchange_counts(const exchange_end* e) noexcept {
  return e != nullptr ? e->stats : exchange_stats{};
}

void exchange_read_ops::issue(exchange_end& e, io::lease_read& op) {
  if (e.reader != nullptr)
    vtr::panic("sim::exchange_stream: a read was issued while another is outstanding");
  if (e.closed) {
    (void)op.end(io::error::closed);
  } else if (!e.rx.empty()) {
    (void)op.deliver(std::move(e.rx.front()));
    e.rx.pop_front();
    unblock_peer(e);
  } else if (e.reset) {
    (void)op.end(io::error::connection_reset);
  } else if (e.eof) {
    (void)op.deliver({});
  } else {
    e.reader = &op;
    e.reader_since = e.sim->now();
  }
}

void exchange_read_ops::cancel(exchange_end& e, io::lease_read& op) noexcept {
  if (e.reader != &op)
    return;
  e.reader = nullptr; // what arrives later stays queued for the next read
  resume_later(e, op.end(io::error::canceled));
}

void exchange_write_ops::issue(exchange_end& e, io::lent_write& op) {
  if (e.closed || e.write_shut) {
    (void)op.end(io::error::closed);
    return;
  }
  if (e.output_broken) {
    (void)op.end(io::error::connection_aborted);
    return;
  }
  if (op.token().requested()) { // canceled before the call: nothing is sent, no end is asked for
    (void)op.end(io::error::canceled);
    return;
  }
  const instant when = e.arrival();
  e.sim->at(when, [&e] { transmit(e); }); // may throw: nothing is linked yet
  op.stream_word = static_cast<std::uint64_t>(when.since_epoch().ns);
  if (op.mode().ends())
    e.write_shut = true;
  e.writes.push_back(op);
}

void exchange_write_ops::cancel(exchange_end& e, io::lent_write& op) noexcept {
  if (!op.linked())
    return;
  io::write_list::erase(op);
  const bool started = op.taken != 0;
  resume_later(e, op.end(io::error::canceled));
  if (!started)
    return;
  // Part of it reached the peer: the output cannot go on. The peer learns it as a reset
  // after what it received; the writes behind this one are aborted.
  e.output_broken = true;
  fail_writes(e, io::error::connection_aborted);
  exchange_end* peer = e.peer;
  peer->reset = true;
  e.sim->after(duration::zero(), [peer] { serve_reader(*peer); });
}

void close_exchange(exchange_end* e, bool reset) noexcept {
  if (e == nullptr || e->closed)
    return;
  e->closed = true;
  e->rx.clear();
  if (io::lease_read* op = e->reader) {
    e->reader = nullptr;
    resume_later(*e, op->end(io::error::closed));
  }
  fail_writes(*e, io::error::closed);
  // The peer reads the end (or the reset) after what already arrived, and its pending
  // writes learn that this end is gone.
  exchange_end* peer = e->peer;
  e->sim->at(e->arrival(), [peer, reset] {
    if (reset)
      peer->reset = true;
    else
      peer->eof = true;
    serve_reader(*peer);
    transmit(*peer);
  });
}

} // namespace vtr::sim::detail

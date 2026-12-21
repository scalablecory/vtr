// Selected simulated exchange mechanics. Ownership and ordered delivery are mirrored
// in src/exchange_stream.cpp: change both; joint stream contract tests cover both.
// Selected release observation replaces only the ordinary exhausted-source timer.
#pragma once

#include <algorithm>
#include <cstring>

namespace vtr::sim::detail {

// Stable endpoint owned by io_backend, including events scheduled after handle close.
template <class Source>
struct selected_exchange_end {
  world* sim;                            // backend's event owner
  Source* source;                        // typed receive source, outlives endpoint
  exchange_config cfg;                   // immutable delivery and receive geometry
  selected_exchange_end* peer = nullptr; // paired stable endpoint
  std::deque<lease> rx;                  // received leases, oldest first
  io::lease_read* reader = nullptr;      // outstanding local read, if pending
  bool reader_ending = false;            // reader reserved for its queued terminal event
  io::write_list writes;                 // issued local writes, in issue order
  time::instant last_arrival{};          // ordered link delivery deadline
  exchange_stats stats;                  // receive/exhaustion counters
  std::uint64_t tag;                     // backend-local trace identity
  bool eof = false;                      // peer output ended after rx
  bool reset = false;                    // peer reset after rx
  bool closed = false;                   // local operations end closed
  bool write_shut = false;               // no writes after shutdown was issued
  bool output_broken = false;            // partial cancellation aborts followers
  bool observing = false;                // close must not destroy a running observer
  task<void> observer;                   // queued source wait, unposted at close

  selected_exchange_end(io_backend& backend, Source& buffers, exchange_config config)
      : sim(&backend.w()), source(&buffers), cfg(config), tag(backend.next_tag()) {}
  time::instant arrival() noexcept {
    last_arrival = std::max(sim->now() + cfg.latency, last_arrival);
    return last_arrival;
  }
  // Close/cancel cannot throw or resume another coroutine inline. Their terminal
  // scheduler admission is unrecoverable on hosted allocation failure.
  template <class Function>
  void terminal_event(time::instant when, Function function) noexcept {
    try {
      sim->at(when, std::move(function));
    } catch (...) {
      panic("sim::selected_exchange_stream: terminal event allocation failed");
    }
  }
  template <class Operation>
  void end_later(Operation& operation, io::error code) noexcept {
    // Admission precedes any unlink/terminal transition. The pending operation's
    // abandonment guard retains storage until this event owns terminal delivery.
    terminal_event(sim->now(), [&operation, code] {
      if (const auto waiter = operation.end(code))
        waiter.resume();
    });
  }
  void end_read_later(io::error code) noexcept {
    if (reader_ending)
      return;
    auto* operation = reader;
    terminal_event(sim->now(), [this, operation, code] {
      const auto waiter = operation->end(code);
      reader = nullptr;
      reader_ending = false;
      if (waiter)
        waiter.resume();
    });
    reader_ending = true;
  }
  void unblock_peer() {
    auto* sender = peer;
    if (!sender->writes.empty())
      sim->after(time::duration::zero(), [sender] { sender->transmit_event(); });
  }
  void serve_reader() {
    if (reader == nullptr || reader_ending)
      return;
    std::coroutine_handle<> waiter;
    if (!rx.empty()) {
      unblock_peer(); // schedule before completing/removing the read
      waiter = reader->deliver(std::move(rx.front()));
      rx.pop_front();
    } else if (reset) {
      waiter = reader->end(io::error::connection_reset);
    } else if (eof) {
      waiter = reader->deliver({});
    } else {
      return;
    }
    reader = nullptr;
    if (waiter)
      waiter.resume();
  }
  void fail_writes_later(io::error code) noexcept {
    while (!writes.empty()) {
      auto& operation = writes.front();
      end_later(operation, code);
      io::write_list::erase(operation);
    }
  }
  // Already in an event/publication observation: terminal delivery needs no new
  // event allocation and cannot strand an ended-but-unresumed continuation.
  void fail_writes_event(io::error code) {
    while (auto* operation = writes.pop_front()) {
      if (const auto waiter = operation->end(code))
        waiter.resume();
    }
  }
  void transmit() {
    while (!writes.empty()) {
      auto& operation = writes.front();
      if (time::instant{static_cast<std::int64_t>(operation.stream_word)} > sim->now())
        return;
      while (operation.linked() && operation.taken < operation.bytes().size()) {
        if (peer->closed) {
          fail_writes_event(io::error::connection_reset);
          return;
        }
        if (peer->rx.size() >= peer->cfg.receive_buffers) {
          ++stats.queue_full;
          return;
        }
        auto buffer = peer->source->try_acquire(peer->cfg.headroom);
        if (!buffer) {
          ++stats.no_buffer;
          return; // peer source publication or queue progress schedules observation
        }
        auto size =
            std::min<std::size_t>(operation.bytes().size() - operation.taken, buffer.tailroom());
        if (cfg.max_chunk != 0)
          size = std::min<std::size_t>(size, 1 + sim->random().below(cfg.max_chunk));
        std::memcpy(buffer.append(static_cast<std::uint32_t>(size)).data(),
                    operation.bytes().data() + operation.taken, size);
        peer->rx.push_back(std::move(buffer));
        operation.taken += size;
        ++peer->stats.buffers_received;
        sim->trace("exchange.deliver", peer->tag, size);
        peer->serve_reader();
      }
      if (!operation.linked())
        continue;
      sim->trace("exchange.write", tag, operation.bytes().size());
      io::write_list::erase(operation);
      const bool shuts = operation.option() == io::write_option::flush_and_shutdown_write;
      const auto waiter = operation.end(io::error{});
      if (shuts) {
        peer->eof = true;
        peer->serve_reader();
      }
      if (waiter)
        waiter.resume();
    }
  }
  // Runs only from a queued observation/event. Exceptions become terminal failures;
  // accepted peer bytes remain queued and drain before reset is observed.
  void fail_output() {
    output_broken = true;
    bool first = true;
    while (auto* operation = writes.pop_front()) {
      const auto waiter =
          operation->end(first ? io::error::io_failure : io::error::connection_aborted);
      first = false;
      if (waiter)
        waiter.resume();
    }
    peer->reset = true;
    peer->serve_reader();
  }
  void transmit_event() {
    try {
      transmit();
    } catch (...) {
      fail_output();
    }
  }
  static task<void> observe(selected_exchange_end* self) {
    for (;;) {
      const auto epoch = self->source->release_epoch();
      (void)co_await self->source->released(epoch);
      // Delivery may resume a user that closes either end. Keep this running
      // frame owned until it returns; close only destroys suspended observers.
      self->observing = true;
      bool failed = false;
      try {
        if (!self->closed && !self->peer->writes.empty())
          self->peer->transmit();
      } catch (...) {
        self->peer->fail_output();
        failed = true;
      }
      self->observing = false;
      if (self->closed || failed)
        co_return;
    }
  }
  void close(bool abortive) noexcept {
    if (closed)
      return;
    closed = true;
    if (!observing)
      observer = {};
    rx.clear();
    if (reader != nullptr)
      end_read_later(io::error::closed);
    fail_writes_later(io::error::closed);
    auto* remote = peer;
    terminal_event(arrival(), [remote, abortive] {
      if (abortive)
        remote->reset = true;
      else
        remote->eof = true;
      try {
        remote->serve_reader();
        remote->transmit();
      } catch (...) {
        remote->fail_output();
      }
    });
  }
};

template <class Source>
void selected_exchange_read_ops<Source>::issue(stream_type& end, io::lease_read& operation) {
  if (end.reader != nullptr)
    panic("sim::selected_exchange_stream: second read outstanding");
  if (end.closed) {
    (void)operation.end(io::error::closed);
  } else if (!end.rx.empty()) {
    end.unblock_peer(); // failure leaves the unissued operation and queued data intact
    (void)operation.deliver(std::move(end.rx.front()));
    end.rx.pop_front();
  } else if (end.reset) {
    (void)operation.end(io::error::connection_reset);
  } else if (end.eof) {
    (void)operation.deliver({});
  } else {
    end.reader = &operation;
  }
}
template <class Source>
void selected_exchange_read_ops<Source>::cancel(stream_type& end,
                                                io::lease_read& operation) noexcept {
  if (end.reader != &operation)
    return;
  end.end_read_later(io::error::canceled);
}
template <class Source>
void selected_exchange_write_ops<Source>::issue(stream_type& end, io::lent_write& operation) {
  if (end.closed || end.write_shut) {
    (void)operation.end(io::error::closed);
    return;
  }
  if (end.output_broken) {
    (void)operation.end(io::error::connection_aborted);
    return;
  }
  const auto when = end.arrival();
  end.sim->at(when, [&end] { end.transmit_event(); });
  operation.stream_word = static_cast<std::uint64_t>(when.since_epoch().ns);
  if (operation.option() == io::write_option::flush_and_shutdown_write)
    end.write_shut = true;
  end.writes.push_back(operation);
}
template <class Source>
void selected_exchange_write_ops<Source>::cancel(stream_type& end,
                                                 io::lent_write& operation) noexcept {
  if (!operation.linked())
    return;
  const bool started = operation.taken != 0;
  end.end_later(operation, io::error::canceled);
  io::write_list::erase(operation);
  if (!started)
    return;
  end.output_broken = true;
  end.fail_writes_later(io::error::connection_aborted);
  auto* remote = end.peer;
  remote->reset = true;
  end.terminal_event(end.sim->now(), [remote] {
    try {
      remote->serve_reader();
    } catch (...) {
      remote->fail_output();
    }
  });
}
} // namespace vtr::sim::detail

namespace vtr::sim {
template <class Source>
std::pair<selected_exchange_stream<Source>, selected_exchange_stream<Source>>
make_selected_exchange_pair(io_backend& backend, Source& first, Source& second,
                            exchange_config cfg) {
  if (!cfg.valid() || cfg.headroom >= first.buffer_size() || cfg.headroom >= second.buffer_size())
    io::raise_failure(io::error::invalid_argument);
  using end_type = detail::selected_exchange_end<Source>;
  auto* left = backend.make_selected<end_type>(backend, first, cfg);
  auto* right = backend.make_selected<end_type>(backend, second, cfg);
  left->peer = right;
  right->peer = left;
  left->observer = end_type::observe(left);
  right->observer = end_type::observe(right);
  left->observer.handle().resume();
  right->observer.handle().resume();
  return {selected_exchange_stream<Source>(left), selected_exchange_stream<Source>(right)};
}
} // namespace vtr::sim

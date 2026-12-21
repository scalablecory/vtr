// Optional owner-core buffer acquisition over a release-publishing source. Queue is
// injected: its node_type holds handle, post(node) queues without allocation or inline
// resumption, and unpost(node) safely removes a queued node. Queue, signal and source
// outlive every acquisition and delivered lease. No executor dependency is required.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/core/intrusive.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/stream.hpp>

namespace vtr::io {

// Release publication shared by selected providers and acquire operations on one core.
// A provider notifier calls operator() after returning storage; allocator recovery
// calls the same publication path. Notifications post waiters without resuming them.
template <class Queue>
class buffer_release_signal {
  struct wait_hook : list_hook {};
  class wait_awaiter;

public:
  explicit buffer_release_signal(Queue& queue) noexcept : queue_(&queue) {}
  buffer_release_signal(const buffer_release_signal&) = delete;
  ~buffer_release_signal() { VTR_ASSERT(waiters_.empty() && operations_ == 0); }

  void operator()() noexcept {
    ++epoch_;
    while (auto* waiter = waiters_.pop_front())
      waiter->post();
  }
  [[nodiscard]] std::uint64_t epoch() const noexcept { return epoch_; }
  // Wait until publication after `observed`, or local cancellation. Single core:
  // registration and the epoch check execute without another coroutine interleaving.
  wait_awaiter changed(std::uint64_t observed, cancel_token token) noexcept {
    return {*this, observed, token};
  }

private:
  class wait_awaiter : public wait_hook, public cancel_registration {
  public:
    wait_awaiter(buffer_release_signal& signal, std::uint64_t observed, cancel_token token) noexcept
        : signal_(&signal), observed_(observed), token_(token) {
      ++signal_->operations_;
    }
    wait_awaiter(const wait_awaiter&) = delete;
    ~wait_awaiter() {
      unregister();
      unlink();
      signal_->queue_->unpost(node_);
      --signal_->operations_;
    }
    bool await_ready() const noexcept { return token_.requested() || observed_ != signal_->epoch_; }
    void await_suspend(std::coroutine_handle<> handle) noexcept {
      node_.handle = handle;
      signal_->waiters_.push_back(*this);
      token_.register_callback(*this, &canceled);
    }
    bool await_resume() noexcept {
      unregister();
      return !token_.requested();
    }
    void post() noexcept {
      unregister();
      signal_->queue_->post(node_);
    }

  private:
    void unlink() noexcept {
      if (wait_hook::linked())
        intrusive_list<wait_awaiter, wait_hook>::erase(*this);
    }
    static void canceled(cancel_registration* registration) noexcept {
      auto& self = *static_cast<wait_awaiter*>(registration);
      self.unlink();
      self.post();
    }
    buffer_release_signal* signal_;    // owner of the registration and queue
    std::uint64_t observed_;           // epoch preceding the failed acquisition
    cancel_token token_;               // local cancellation, valid through observation
    typename Queue::node_type node_{}; // intrusive queued continuation, owned here
  };

  Queue* queue_;                                    // owner-core scheduling policy
  intrusive_list<wait_awaiter, wait_hook> waiters_; // exhausted acquisitions, not queued
  std::uint64_t epoch_ = 0;                         // incremented once per publication
  std::size_t operations_ = 0;                      // includes queued but unobserved waits
};

// Optional source capability. Pool publishes every release through `signal`, including
// acquisitions through aliases. General foreign leases remain independent of this
// source. Queue and pool must outlive this view, pending acquisitions and leases.
template <buffer_source Pool, class Queue>
class waitable_buffer_source {
public:
  waitable_buffer_source(Pool& pool, buffer_release_signal<Queue>& signal) noexcept
      : pool_(&pool), signal_(&signal) {}
  [[nodiscard]] std::uint32_t buffer_size() const noexcept { return pool_->buffer_size(); }
  [[nodiscard]] Pool& provider() const noexcept { return *pool_; }
  [[nodiscard]] std::uint64_t release_epoch() const noexcept { return signal_->epoch(); }
  // Queued release/recovery observation for selected native receive engines. The
  // returned registration must be destroyed before this source, signal and queue.
  auto released(std::uint64_t observed, cancel_token token = {}) noexcept {
    return signal_->changed(observed, token);
  }
  [[nodiscard]] vtr::lease try_acquire(std::uint32_t headroom = 0) noexcept {
    return pool_->try_acquire(headroom);
  }
  // Uses one default task frame (allocation failure follows the frame pool panic
  // policy). Throws invalid_argument for headroom leaving no readable byte. Exhaustion
  // waits for publication; cancellation returns a value without reclaiming other leases.
  vtr::task<outcome<vtr::lease>> acquire(std::uint32_t headroom = 0, cancel_token token = {}) {
    if (headroom >= buffer_size())
      vtr::raise<vtr::invalid_argument>(error::invalid_argument);
    for (;;) {
      if (token.requested())
        co_return std::unexpected(error::canceled);
      const auto observed = signal_->epoch();
      auto buffer = pool_->try_acquire(headroom);
      if (buffer)
        co_return std::move(buffer);
      const bool available = co_await signal_->changed(observed, token);
      if (!available)
        co_return std::unexpected(error::canceled);
    }
  }
  void notify_recovery() noexcept { (*signal_)(); }

private:
  Pool* pool_;                           // selected provider; every release publishes
  buffer_release_signal<Queue>* signal_; // stable release and recovery registrations
};

} // namespace vtr::io

// Selected source-preserving provided-buffer receive path. Ordinary ring and TCP
// exchange implementations retain native storage through terminal completion.
// Source, signal, queue and owner ring outlive this binding, its streams and leases;
// all access takes place on their owner core. No source polling timer is used.
// Pass this binding as the loop's blocking source to observe native slot/SQE capacity.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/uring/exchange.hpp>

namespace vtr::uring {

namespace detail {
// Selected capacity observation submits native work; it never resumes a continuation.
bool retry_selected_capacity(buffer_ring& buffers, buffer_waiter* waiter) noexcept;
} // namespace detail

// A native provided-buffer ring with an owned queued source-release observer.
// Uses one default-pool task frame; frame exhaustion follows its panic policy.
template <class Source>
class selected_buffer_ring {
public:
  // Registers native resources even when the source is exhausted. Resource/config
  // failures throw as buffer_ring; source exhaustion leaves an empty/partial ring.
  selected_buffer_ring(ring& owner, Source& source, buffer_ring_config cfg = {})
      : source_(&source), buffers_(owner, source.provider(), empty_config(source, cfg)),
        observer_(observe(this)) {
    buffers_.configure_selected_spare(cfg.spare);
    observer_.handle().resume();
  }
  selected_buffer_ring(const selected_buffer_ring&) = delete;
  selected_buffer_ring& operator=(const selected_buffer_ring&) = delete;
  // observer_ is destroyed/unposted before buffers_ unregisters its native group.
  ~selected_buffer_ring() = default;
  [[nodiscard]] Source& source() const noexcept { return *source_; }
  [[nodiscard]] buffer_ring& native() noexcept { return buffers_; }
  [[nodiscard]] const buffer_ring_stats& stats() const noexcept { return buffers_.stats(); }

  // Blocking event source for the owner ring and this selected registration. Capacity
  // inspection never acquires source storage or resumes waiting operations inline.
  bool poll() noexcept {
    const bool progress = buffers_.owner().poll();
    return buffers_.recover_capacity(&detail::retry_selected_capacity) || progress;
  }
  void wait(time::instant deadline) noexcept {
    if (buffers_.recover_capacity(&detail::retry_selected_capacity))
      return; // submit on the next poll rather than sleeping with eligible work
    buffers_.owner().wait(deadline);
    (void)buffers_.recover_capacity(&detail::retry_selected_capacity);
  }

private:
  static buffer_ring_config empty_config(Source& source, buffer_ring_config cfg) {
    if (!cfg.valid() || source.buffer_size() <= cfg.headroom)
      io::raise_failure(io::error::invalid_argument);
    cfg.spare = 0;
    return cfg;
  }
  static task<void> observe(selected_buffer_ring* self) {
    for (;;) {
      // Recovery only acquires source storage, never returns it. Snapshot before
      // recovery closes a publication occurring between retry and registration.
      const auto epoch = self->source_->release_epoch();
      self->buffers_.recover_source();
      (void)co_await self->source_->released(epoch);
    }
  }

  Source* source_;      // selected source bound to the native ring's actual provider
  buffer_ring buffers_; // unchanged native registration, entries and ownership
  task<void> observer_; // owned publication wait; unposts on binding destruction
};

// Selected handle retaining the ordinary kernel operation/terminal ownership engine.
// Borrowed writes retain their ordering and caller-kept immutable-storage contract.
template <class Source>
class source_tcp_exchange_stream : public tcp_exchange_stream {
public:
  // Binding outlives this stream, its native operations and delivered reader leases.
  source_tcp_exchange_stream(tcp_stream&& from, selected_buffer_ring<Source>& binding)
      : tcp_exchange_stream(std::move(from), binding.native()), source_(&binding.source()) {}
  source_tcp_exchange_stream(source_tcp_exchange_stream&&) noexcept = default;
  source_tcp_exchange_stream& operator=(source_tcp_exchange_stream&&) noexcept = default;
  [[nodiscard]] Source& buffers() noexcept { return *source_; }

private:
  Source* source_; // source capability of the actual receive registration
};

} // namespace vtr::uring

// Selected source-preserving simulated exchange. Delivery retains link latency and
// ordered borrowed writes; source exhaustion waits for queued release/recovery,
// without retry timers. Backend, sources, signals and queues outlive endpoints,
// their scheduled events and delivered leases on the owning core.
// Delivery allocation failures end pending output with io_failure and abort its
// followers. Close/cancel terminal-event allocation failure panics: those noexcept
// calls cannot allocate a replacement event or resume another coroutine inline.
#pragma once

#include <deque>
#include <vtr/coro/task.hpp>
#include <vtr/sim/exchange_stream.hpp>

namespace vtr::sim {
namespace detail {
template <class Source>
struct selected_exchange_end;

// Selected read dispatch; endpoint state remains backend-owned through events.
template <class Source>
struct selected_exchange_read_ops {
  using stream_type = selected_exchange_end<Source>;
  static void issue(stream_type& end, io::lease_read& operation);
  static void cancel(stream_type& end, io::lease_read& operation) noexcept;
};
// Selected borrowed-write dispatch, retaining issue order and terminal ownership.
template <class Source>
struct selected_exchange_write_ops {
  using stream_type = selected_exchange_end<Source>;
  static void issue(stream_type& end, io::lent_write& operation);
  static void cancel(stream_type& end, io::lent_write& operation) noexcept;
};
} // namespace detail

// Source-bound native simulated stream. Each end owns one default task-pool frame
// for release observation; no frame or notification state is added to ordinary ends.
template <class Source>
class selected_exchange_stream {
  using end_type = detail::selected_exchange_end<Source>;

public:
  using read_awaiter = io::read_awaiter<detail::selected_exchange_read_ops<Source>>;
  using write_awaiter = io::write_awaiter<detail::selected_exchange_write_ops<Source>>;
  explicit selected_exchange_stream(end_type* end) noexcept : end_(end) {}
  selected_exchange_stream(selected_exchange_stream&& other) noexcept
      : end_(std::exchange(other.end_, nullptr)) {}
  selected_exchange_stream& operator=(selected_exchange_stream&& other) noexcept {
    if (this != &other) {
      close();
      end_ = std::exchange(other.end_, nullptr);
    }
    return *this;
  }
  ~selected_exchange_stream() { close(); }
  read_awaiter read(io::cancel_token token = {}) { return {state(), token}; }
  write_awaiter write(std::span<const std::byte> bytes,
                      io::write_option option = io::write_option::none,
                      io::cancel_token token = {}) {
    return {state(), bytes, option, token};
  }
  [[nodiscard]] Source& buffers() noexcept { return *state().source; }
  [[nodiscard]] exchange_stats stats() const noexcept {
    return end_ != nullptr ? end_->stats : exchange_stats{};
  }
  void close() noexcept {
    if (end_ != nullptr)
      end_->close(false);
  }
  void abort() noexcept {
    if (end_ != nullptr)
      end_->close(true);
  }

private:
  end_type& state() const noexcept {
    VTR_ASSERT(end_ != nullptr);
    return *end_;
  }
  end_type* end_; // backend-owned stable state; null after a move
};

// Both sources use the same capability type. Invalid geometry throws
// invalid_argument before allocating ends; backend allocation may throw bad_alloc.
template <class Source>
std::pair<selected_exchange_stream<Source>, selected_exchange_stream<Source>>
make_selected_exchange_pair(io_backend& backend, Source& first, Source& second,
                            exchange_config cfg = {});

} // namespace vtr::sim

#include <vtr/sim/detail/selected_exchange_impl.hpp>

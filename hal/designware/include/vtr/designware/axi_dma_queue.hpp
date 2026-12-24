// Leases moved by one DW_axi_dmac channel (axi_dmac.hpp), as awaiters: the shape of
// hal/bcm2835's dma_channel (copy, to_peripheral, from_peripheral; a completion with the
// status, the bytes moved and the leases back).
//   copy(src, dst)            src's bytes into dst's (the same size)
//   to_peripheral(src, p)     src's bytes to a peripheral's FIFO register, paced by its
//                             handshake, the register's address fixed
//   from_peripheral(dst, p)   dst's bytes from a peripheral's FIFO register, paced alike
// Every address comes from the controller's DMA domain (decision 0039): the source mapped
// to_device (cleaned), the destination from_device (invalidated when mapped and again when
// unmapped, after the engine is done and before the completion hands the lease back).
// A copy moves 32-bit items when both ends and the length allow, else bytes.
//
// poll() starts the queue's head (begin()), reads the channel (check()) and completes:
// done; fault when the engine reported an error or a register read all ones; timeout with
// what moved when the transfer outlives its bound (its bytes at min_bytes_per_second, plus
// `slack`); canceled with what moved when its token was requested (a queued one never
// starts). A stop the channel does not take (wedged) completes the transfer as fault but
// keeps its leases (the engine may still write them): they stay in the queue's slot, one
// slot fewer, until the queue is destroyed. Cancellation is not reclamation: a lease comes
// back only after the channel is known to be idle.
//
// Polled (the controller without `interrupts`), poll() is due every `poll_every` while a
// transfer runs; with interrupts, at its bound, and whenever the controller's line fires.
//
// Context: one core; poll() is not interrupt-safe.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/core/address.hpp>
#include <vtr/designware/axi_dmac.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/machine/dma_lines.hpp>
#include <vtr/time/time.hpp>

namespace vtr::designware {

// A peripheral end: its FIFO register as the engine sees it, the handshake that paces it,
// the register's width (1, 2 or 4 bytes) and the items one request moves (dma_plan::burst).
struct dma_peripheral {
  dma_addr address{};
  std::uint8_t handshake = 0;
  std::uint8_t width_bytes = 4;
  std::uint16_t burst = 1;
};

// A transfer's end.
struct dma_completion {
  dma_result<void> status;
  std::uint32_t transferred = 0; // bytes the engine reports moved
  vtr::lease buffer;             // the source of a copy or a to_peripheral; the destination
                                 // of a from_peripheral (empty when a wedged channel kept it)
  vtr::lease destination;        // a copy's destination
};

// A queue's choices; copied in.
struct dma_queue_config {
  std::uint32_t min_bytes_per_second = 1'000'000;      // the bound's rate: slower is timeout
  time::duration slack = time::milliseconds(10);       // added to each transfer's bound
  time::duration poll_every = time::microseconds(100); // polled: how often poll() is due
  std::uint8_t priority = 0;                           // the channel's priority, 0 to 7
  // Refuses a rate of 0, a negative slack, a poll interval of 0 or less, a priority past 7;
  // the queue refuses every transfer (invalid_argument) while its config is not valid.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return min_bytes_per_second != 0 && slack >= time::duration::zero() &&
           poll_every > time::duration::zero() && priority <= 7;
  }
};

// What a queue counted since it was built.
struct dma_queue_stats {
  std::uint64_t timeouts = 0, faults = 0, unaddressable = 0, quarantined = 0;
};

namespace detail {
enum class dma_kind : std::uint8_t { copy, to_peripheral, from_peripheral };
// A request: what kind, the peripheral end, a copy's destination.
struct dma_params {
  dma_kind kind = dma_kind::copy;
  dma_peripheral peripheral{};
  vtr::lease* second = nullptr; // a copy's destination, taken by submit
};
// A queued transfer's state: set by submit, `transferred` by its end.
struct dma_payload {
  dma_params params{};
  vtr::lease second; // a copy's destination, until the transfer ends
  bool cancel = false;
  std::uint32_t transferred = 0;
};
} // namespace detail

// One claimed channel's queue (see the header comment). Neither copied nor moved: its
// awaiters point at it. The controller and `clock` outlive it.
template <class Dmac, time::clock Clock, std::size_t Depth = 4>
class axi_dma_queue {
  using queue_type = io::op_queue<detail::dma_payload, Depth>;
  using slot = typename queue_type::slot;
  using dir = machine::dma_direction;

public:
  // io::slot_awaiter's policy. For the awaiter only.
  struct transfer_ops {
    using backend_type = axi_dma_queue;
    using table_type = typename queue_type::table_type;
    using params_type = detail::dma_params;
    using result_type = dma_completion;
    static table_type& table(axi_dma_queue& queue) noexcept { return queue.q_.table(); }
    static io::result<bool> submit(axi_dma_queue& queue, slot& op,
                                   const params_type& params) noexcept {
      return queue.submit(op, params);
    }
    static void cancel(axi_dma_queue&, slot& op) noexcept { op.payload.cancel = true; }
    static result_type finish(axi_dma_queue&, slot& op) noexcept {
      dma_result<void> st{};
      if (0 > op.result)
        st = std::unexpected(static_cast<dma_error>(-op.result));
      if (op.retained) // the channel is wedged: the leases stay with the slot
        return {st, op.payload.transferred, {}, {}};
      return {st, op.payload.transferred, std::move(op.buffer), std::move(op.payload.second)};
    }
    static result_type fail(io::error why, vtr::lease&& buffer) noexcept {
      return {std::unexpected(why == io::error::no_buffer_space ? dma_error::no_buffer_space
                              : why == io::error::canceled      ? dma_error::canceled
                              : why == io::error::unsupported   ? dma_error::unsupported
                                                                : dma_error::invalid_argument),
              0,
              std::move(buffer),
              {}};
    }
  };
  using awaiter = io::slot_awaiter<transfer_ops>;

  axi_dma_queue(typename Dmac::channel ch, Clock& clock, const dma_queue_config& cfg = {}) noexcept
      : ch_(std::move(ch)), clock_(&clock), cfg_(cfg),
        interrupts_(ch_ && ch_.controller().config().interrupts) {}
  axi_dma_queue(const axi_dma_queue&) = delete;
  axi_dma_queue& operator=(const axi_dma_queue&) = delete;

  // A copy's awaiter: the slot awaiter, and the destination until the queue takes it (a
  // copy refused or canceled before it was submitted hands it back in the completion). Not
  // movable: await it where it is made.
  class copy_awaiter {
  public:
    copy_awaiter(axi_dma_queue& queue, vtr::lease src, vtr::lease dst,
                 io::cancel_token cancel) noexcept
        : dst_(std::move(dst)),
          inner_(queue, std::move(src), detail::dma_params{detail::dma_kind::copy, {}, &dst_},
                 cancel) {}
    copy_awaiter(const copy_awaiter&) = delete;
    copy_awaiter& operator=(const copy_awaiter&) = delete;
    bool await_ready() noexcept { return inner_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> waiter) noexcept {
      return inner_.await_suspend(waiter);
    }
    dma_completion await_resume() noexcept {
      dma_completion done = inner_.await_resume();
      if (!done.destination && dst_)
        done.destination = std::move(dst_);
      return done;
    }

  private:
    vtr::lease dst_;
    awaiter inner_;
  };

  // Refusals complete at once: invalid_argument (empty, or a copy's ends of different
  // sizes), unsupported (a peripheral's width or burst the plan refuses, a length or buffer
  // not a whole number of its items, or, under a domain that is not coherent, a destination
  // that shares its first or last cache line: machine::owns_dma_lines), no_buffer_space
  // (Depth in flight); at the head, unaddressable (the domain refused a buffer) and what
  // begin() refuses.
  copy_awaiter copy(vtr::lease src, vtr::lease dst, io::cancel_token cancel = {}) noexcept {
    return {*this, std::move(src), std::move(dst), cancel};
  }
  awaiter to_peripheral(vtr::lease src, dma_peripheral end, io::cancel_token cancel = {}) noexcept {
    return {*this, std::move(src), detail::dma_params{detail::dma_kind::to_peripheral, end},
            cancel};
  }
  awaiter from_peripheral(vtr::lease dst, dma_peripheral end,
                          io::cancel_token cancel = {}) noexcept {
    return {*this, std::move(dst), detail::dma_params{detail::dma_kind::from_peripheral, end},
            cancel};
  }

  // --- io::event_source -----------------------------------------------------------------
  // Completes canceled queued transfers, moves the active one on and starts the next. True
  // if it completed one.
  bool poll() noexcept {
    bool any = false;
    for (;;) {
      if (q_.complete_canceled(-static_cast<std::int64_t>(dma_error::canceled))) {
        any = true;
        continue;
      }
      if (active_ == nullptr) {
        const bool refused = start_next();
        if (active_ == nullptr && !refused)
          break;
        any = any || refused;
        continue;
      }
      if (!step())
        break;
      any = true;
    }
    return any;
  }
  // When poll() must run again at the latest (instant::max() when nothing waits): at once
  // after a cancel, which only sets a flag.
  [[nodiscard]] time::instant next_due() const noexcept {
    if (q_.any_canceled() || (active_ != nullptr && active_->payload.cancel))
      return time::instant::min();
    if (active_ != nullptr) {
      if (interrupts_)
        return deadline_;
      return poll_due_ < deadline_ ? poll_due_ : deadline_;
    }
    return q_.empty() ? time::instant::max() : time::instant::min();
  }

  [[nodiscard]] std::size_t in_flight() const noexcept { return q_.in_flight(); }
  [[nodiscard]] const dma_queue_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] typename Dmac::channel& channel() noexcept { return ch_; }

private:
  [[nodiscard]] static bool aligned(const void* at, std::uint32_t width) noexcept {
    return (reinterpret_cast<std::uintptr_t>(at) & (width - 1u)) == 0;
  }

  io::result<bool> submit(slot& op, const detail::dma_params& params) noexcept {
    const bool copying = params.kind == detail::dma_kind::copy;
    if (copying && params.second == nullptr)
      return std::unexpected(io::error::invalid_argument);
    const std::uint32_t n = op.buffer.size();
    if (n == 0 || (copying && params.second->size() != n) || !cfg_.valid())
      return std::unexpected(io::error::invalid_argument);
    if (!copying) {
      const dma_peripheral& end = params.peripheral;
      const std::uint32_t w = end.width_bytes;
      if ((w != 1 && w != 2 && w != 4) || msize_code(end.burst) < 0 || n % w != 0 ||
          !aligned(op.buffer.bytes().data(), w) || end.address.value % w != 0)
        return std::unexpected(io::error::unsupported);
    }
    if (params.kind != detail::dma_kind::to_peripheral &&
        !machine::owns_dma_lines<typename Dmac::domain_type>(copying ? *params.second : op.buffer,
                                                             0, n))
      return std::unexpected(io::error::unsupported);
    op.payload.params = params;
    op.payload.params.second = nullptr;
    if (copying)
      op.payload.second = std::move(*params.second);
    op.payload.cancel = false;
    op.payload.transferred = 0;
    q_.push(op);
    return false;
  }

  // The plan for the active transfer whose ends the engine sees at `first` (its buffer) and
  // `second` (a copy's destination), into `block`.
  [[nodiscard]] dma_plan plan_for(std::uint64_t first, std::uint64_t second,
                                  dma_block& block) const noexcept {
    const detail::dma_params& params = active_->payload.params;
    const std::uint32_t n = active_->buffer.size();
    dma_plan plan{};
    plan.priority = cfg_.priority;
    if (params.kind == detail::dma_kind::copy) {
      const bool words = n % 4 == 0 && first % 4 == 0 && second % 4 == 0;
      plan.width_bytes = words ? 4 : 1;
      plan.burst = 4;
      block = {first, second, n, false, false};
    } else {
      const dma_peripheral& end = params.peripheral;
      const bool out = params.kind == detail::dma_kind::to_peripheral;
      plan.flow = out ? dma_flow::mem_to_peripheral : dma_flow::peripheral_to_mem;
      plan.handshake = end.handshake;
      plan.width_bytes = end.width_bytes;
      plan.burst = end.burst;
      block = out ? dma_block{first, end.address.value, n, false, true}
                  : dma_block{end.address.value, first, n, true, false};
    }
    plan.blocks = std::span<const dma_block>(&block, 1);
    return plan;
  }

  // Maps the head's leases and begins it; true when it was refused (completed at once).
  bool start_next() noexcept {
    io::op_id id{};
    slot* op = q_.front(id);
    if (op == nullptr)
      return false;
    q_.pop();
    active_ = op;
    active_id_ = id;
    auto& domain = ch_.controller().domain();
    const detail::dma_kind kind = op->payload.params.kind;
    first_dir_ = kind == detail::dma_kind::from_peripheral ? dir::from_device : dir::to_device;
    const auto first = domain.map(op->buffer, first_dir_);
    if (!first) {
      ++stats_.unaddressable;
      return complete(0, dma_error::unaddressable);
    }
    mapped_first_ = true;
    std::uint64_t second = 0;
    if (kind == detail::dma_kind::copy) {
      const auto b = domain.map(op->payload.second, dir::from_device);
      if (!b) {
        unmap_all();
        ++stats_.unaddressable;
        return complete(0, dma_error::unaddressable);
      }
      mapped_second_ = true;
      second = b->value;
    }
    dma_block block{};
    const auto t = ch_.begin(plan_for(first->value, second, block));
    if (!t) {
      unmap_all();
      const dma_error why = t.error();
      stats_.unaddressable += why == dma_error::unaddressable ? 1u : 0u;
      return complete(0, why);
    }
    ticket_ = *t;
    const time::instant now = clock_->now();
    const std::uint64_t ns =
        std::uint64_t{op->buffer.size()} * 1'000'000'000ull / cfg_.min_bytes_per_second;
    deadline_ = now + time::nanoseconds(static_cast<std::int64_t>(ns)) + cfg_.slack;
    poll_due_ = now + cfg_.poll_every;
    return false;
  }

  // After the engine is done with them: the destination's unmap invalidates what the CPU
  // may have fetched meanwhile.
  void unmap_all() noexcept {
    auto& domain = ch_.controller().domain();
    if (mapped_second_)
      domain.unmap(active_->payload.second, dir::from_device);
    if (mapped_first_)
      domain.unmap(active_->buffer, first_dir_);
    mapped_first_ = mapped_second_ = false;
  }

  bool step() noexcept {
    const time::instant now = clock_->now();
    dma_status st = ch_.check(ticket_);
    if (st.state == dma_state::running) {
      const bool canceled = active_->payload.cancel;
      if (!canceled && now < deadline_) {
        poll_due_ = now + cfg_.poll_every;
        return false;
      }
      if (!canceled)
        ++stats_.timeouts;
      st = ch_.stop(ticket_);
      if (st.state == dma_state::stopped)
        st.error = canceled ? dma_error::canceled : dma_error::timeout;
    }
    if (st.state == dma_state::done) {
      unmap_all();
      return complete(st.transferred, dma_error{});
    }
    if (st.state == dma_state::failed && ch_.wedged()) {
      ++stats_.quarantined;
      return quarantine(st.transferred);
    }
    unmap_all();
    if (st.state != dma_state::stopped)
      ++stats_.faults;
    return complete(st.transferred, st.state == dma_state::stopped ? st.error : dma_error::fault);
  }

  bool complete(std::uint32_t transferred, dma_error e) noexcept {
    slot* s = std::exchange(active_, nullptr);
    s->payload.transferred = transferred;
    // An abandoned slot is released here, and its payload (the destination) with it.
    q_.complete(active_id_, e == dma_error{} ? 0 : -static_cast<std::int64_t>(e));
    return true;
  }

  // The channel would not stop: the waiter learns fault, the leases stay in the slot (still
  // mapped) for as long as the queue lives.
  bool quarantine(std::uint32_t transferred) noexcept {
    slot* s = std::exchange(active_, nullptr);
    s->payload.transferred = transferred;
    mapped_first_ = mapped_second_ = false;
    if (auto h =
            q_.table().complete_retained(active_id_, -static_cast<std::int64_t>(dma_error::fault)))
      h.resume();
    return true;
  }

  typename Dmac::channel ch_;
  Clock* clock_;
  dma_queue_config cfg_;
  bool interrupts_; // the controller's: the line wakes poll(), so no periodic poll
  queue_type q_;
  // The active transfer: its slot and id, the channel's ticket, its bound and next poll,
  // and which of its leases are mapped (the first one's direction).
  slot* active_ = nullptr;
  io::op_id active_id_{};
  dma_ticket ticket_{};
  time::instant deadline_{}, poll_due_{};
  dir first_dir_ = dir::to_device;
  bool mapped_first_ = false, mapped_second_ = false;
  dma_queue_stats stats_{};
};

} // namespace vtr::designware

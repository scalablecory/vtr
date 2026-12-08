// Interrupt-safe completion handoff (decision 0016). This is the only place the single-core
// profile uses atomics.
//
// An interrupt handler (or, on a hosted build, another thread or a signal handler) calls
// irq_line::raise(); it only sets bits in an atomic word and never touches the executor,
// the ready queue or any coroutine. The core's loop polls the interrupt_source, which
// claims the pending bits and posts the tasks waiting on those lines. Raising is idempotent
// until the next poll: interrupts coalesce, so drivers must drain their device on each
// wakeup.
//
// Idle race: the platform must check `pending()` with interrupts disabled before halting
// (`cli; if (!pending()) sti; hlt`), so a raise between the check and the halt wakes it.
#pragma once

#include <atomic>
#include <cstdint>
#include <vtr/core/panic.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>

namespace vtr::exec {

class interrupt_source;

// Up to 64 lines per source; each line has at most one waiting task.
class interrupt_source {
public:
  static constexpr unsigned max_lines = 64;
  explicit interrupt_source(executor& ex) noexcept : ex_(&ex) {}

  // Interrupt context: async-signal-safe, lock-free, bounded.
  // A line past max_lines is a composition error (the shift would be undefined): it
  // panics rather than raising some other line.
  void raise(unsigned line) noexcept {
    VTR_ASSERT(line < max_lines);
    pending_.fetch_or(std::uint64_t{1} << line, std::memory_order_release);
  }
  [[nodiscard]] bool pending() const noexcept {
    return pending_.load(std::memory_order_acquire) != 0;
  }
  // For interrupt entry code that cannot include this header (built without SSE): the
  // word raise() sets bits in, with release order.
  std::atomic<std::uint64_t>& pending_word() noexcept { return pending_; }

  // Thread context: claims raised lines and posts their waiters. Lines raised with no
  // waiter are remembered and satisfy the next wait immediately.
  bool poll() noexcept {
    // A plain load first: the loop polls on every pass, and a locked exchange each time
    // (a full barrier on x86) would be paid even when nothing was raised.
    if (pending_.load(std::memory_order_relaxed) == 0)
      return false;
    std::uint64_t bits = pending_.exchange(0, std::memory_order_acquire);
    if (!bits)
      return false;
    latched_ |= bits;
    bool any = false;
    for (std::uint64_t b = latched_ & waiting_mask(); b; b &= b - 1) {
      unsigned line = static_cast<unsigned>(__builtin_ctzll(b));
      latched_ &= ~(std::uint64_t{1} << line);
      waiter* w = waiters_[line];
      clear_waiter(line);
      w->unregister();
      w->fired = true;
      ex_->post(w->node);
      any = true;
    }
    ++stats_polls_;
    return any || bits;
  }

  struct waiter : io::cancel_registration {
    schedule_node node{};
    interrupt_source* src = nullptr;
    unsigned line = 0;
    bool fired = false;
    bool canceled = false;
  };

  class awaiter {
  public:
    awaiter(interrupt_source& s, unsigned line, io::cancel_token t) noexcept : t_(t) {
      VTR_ASSERT(line < max_lines);
      w_.src = &s;
      w_.line = line;
    }
    awaiter(const awaiter&) = delete;
    ~awaiter() {
      w_.unregister();
      if (w_.src->waiters_[w_.line] == &w_)
        w_.src->clear_waiter(w_.line);
      w_.src->ex_->unpost(w_.node); // destroyed after it fired, before it ran
    }
    bool await_ready() noexcept {
      auto& s = *w_.src;
      const std::uint64_t bit = std::uint64_t{1} << w_.line;
      if (s.latched_ & bit) {
        s.latched_ &= ~bit;
        w_.fired = true;
        return true;
      }
      return false;
    }
    bool await_suspend(std::coroutine_handle<> h) noexcept {
      if (t_.requested()) {
        w_.canceled = true;
        return false;
      }
      auto& s = *w_.src;
      VTR_ASSERT(s.waiters_[w_.line] == nullptr); // one waiter per line
      w_.node.handle = h;
      s.set_waiter(w_.line, &w_);
      t_.register_callback(w_, &on_cancel);
      return true;
    }
    io::result<void> await_resume() noexcept {
      if (!w_.fired)
        return std::unexpected(io::error::canceled);
      return {};
    }

  private:
    static void on_cancel(io::cancel_registration* r) noexcept {
      auto* w = static_cast<waiter*>(r);
      if (w->src->waiters_[w->line] == w) {
        w->src->clear_waiter(w->line);
        w->canceled = true;
        w->src->ex_->post(w->node);
      }
    }
    waiter w_;
    io::cancel_token t_;
  };

  // Completes once `line` has been raised (since the previous wait on it).
  awaiter wait(unsigned line, io::cancel_token t = {}) noexcept { return {*this, line, t}; }
  [[nodiscard]] std::uint64_t polls() const noexcept { return stats_polls_; }

private:
  // Lines with a waiter, kept in step with waiters_ so poll() does not scan every line.
  std::uint64_t waiting_mask() const noexcept { return waiting_; }
  void set_waiter(unsigned line, waiter* w) noexcept {
    waiters_[line] = w;
    waiting_ |= std::uint64_t{1} << line;
  }
  void clear_waiter(unsigned line) noexcept {
    waiters_[line] = nullptr;
    waiting_ &= ~(std::uint64_t{1} << line);
  }

  executor* ex_;
  std::atomic<std::uint64_t> pending_{0};
  std::uint64_t latched_ = 0;
  waiter* waiters_[max_lines]{};
  std::uint64_t waiting_ = 0;
  std::uint64_t stats_polls_ = 0;
};
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

} // namespace vtr::exec

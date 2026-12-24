// Interrupt-safe completion handoff (decision 0016). This is the only place the single-core
// profile uses atomics.
//
// An interrupt handler (or, on a hosted build, another thread or a signal handler) calls
// interrupt_sink::raise(); it only sets bits in an atomic word and never touches the
// executor, the ready queue or any coroutine. The core's loop polls the interrupt_source,
// which claims the pending bits and posts the tasks waiting on those lines. Raising is
// idempotent until the next poll: interrupts coalesce, so drivers must drain their device on
// each wakeup.
//
// Idle race: the platform must check `pending()` with interrupts disabled before halting
// (`cli; if (!pending()) sti; hlt`), so a raise between the check and the halt wakes it.
//
// Where a handler shuts the line that it takes, because the device holds it until a
// coroutine serves it, a source with a gate opens the line again: a wait that goes to sleep
// says that all the last interrupt brought is served (decision 0237).
#pragma once

#include <atomic>
#include <bit>
#include <concepts>
#include <cstdint>
#include <type_traits>
#include <vtr/core/panic.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>

namespace vtr::exec {

// One bit per line in the widest word whose atomics are lock-free without help: 64 lines
// on 64-bit cores, 32 on a 32-bit one (Cortex-M has no 64-bit atomic read-modify-write,
// and a lock or interrupt mask in raise() would break the interrupt-context contract).
// Each line has at most one waiting task.
using interrupt_word = std::conditional_t<std::atomic<std::uint64_t>::is_always_lock_free,
                                          std::uint64_t, std::uint32_t>;

// What a handler sees of a source, whatever its gate: lines to raise. It also holds the
// lines' waiters and the poll that wakes them. A program makes a source, not a sink.
class interrupt_sink {
public:
  using word = interrupt_word;
  static constexpr unsigned max_lines = sizeof(word) * 8;

  // Interrupt context: async-signal-safe, lock-free, bounded.
  // A line past max_lines is a composition error (the shift would be undefined): it
  // panics rather than raising some other line.
  void raise(unsigned line) noexcept {
    VTR_ASSERT(line < max_lines);
    pending_.fetch_or(word{1} << line, std::memory_order_release);
  }
  [[nodiscard]] bool pending() const noexcept {
    return pending_.load(std::memory_order_acquire) != 0;
  }
  // For interrupt entry code that cannot include this header (built without SSE): the
  // word raise() sets bits in, with release order.
  std::atomic<word>& pending_word() noexcept { return pending_; }

  // Thread context: claims raised lines and posts their waiters. Lines raised with no
  // waiter are remembered and satisfy the next wait immediately.
  bool poll() noexcept {
    // A plain load first: the loop polls on every pass, and a locked exchange each time
    // (a full barrier on x86) would be paid even when nothing was raised.
    if (pending_.load(std::memory_order_relaxed) == 0)
      return false;
    word bits = pending_.exchange(0, std::memory_order_acquire);
    if (!bits)
      return false;
    latched_ |= bits;
    bool any = false;
    for (word b = latched_ & waiting_mask(); b; b &= b - 1) {
      unsigned line = static_cast<unsigned>(std::countr_zero(b));
      latched_ &= ~(word{1} << line);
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
  [[nodiscard]] std::uint64_t polls() const noexcept { return stats_polls_; }

protected:
  explicit interrupt_sink(executor& ex) noexcept : ex_(&ex) {}

  struct waiter : io::cancel_registration {
    schedule_node node{};
    interrupt_sink* src = nullptr;
    unsigned line = 0;
    bool fired = false;
    bool canceled = false;
  };

  // A wait without its gate, which basic_interrupt_source::awaiter adds.
  class line_wait {
  public:
    line_wait(interrupt_sink& source, unsigned line, io::cancel_token token) noexcept : t_(token) {
      VTR_ASSERT(line < max_lines);
      w_.src = &source;
      w_.line = line;
    }
    line_wait(const line_wait&) = delete;
    ~line_wait() {
      w_.unregister();
      if (w_.src->waiters_[w_.line] == &w_)
        w_.src->clear_waiter(w_.line);
      w_.src->ex_->unpost(w_.node); // destroyed after it fired, before it ran
    }
    bool await_ready() noexcept {
      auto& s = *w_.src;
      const word bit = word{1} << w_.line;
      if (s.latched_ & bit) {
        s.latched_ &= ~bit;
        w_.fired = true;
        return true;
      }
      return false;
    }
    bool await_suspend(std::coroutine_handle<> waiting) noexcept {
      if (t_.requested()) {
        w_.canceled = true;
        return false;
      }
      auto& s = *w_.src;
      VTR_ASSERT(s.waiters_[w_.line] == nullptr); // one waiter per line
      w_.node.handle = waiting;
      s.set_waiter(w_.line, &w_);
      t_.register_callback(w_, &on_cancel);
      return true;
    }
    io::result<void> await_resume() noexcept {
      if (!w_.fired)
        return std::unexpected(io::error::canceled);
      return {};
    }

  protected:
    [[nodiscard]] unsigned line() const noexcept { return w_.line; }
    [[nodiscard]] interrupt_sink& source() const noexcept { return *w_.src; }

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

private:
  // Lines with a waiter, kept in step with waiters_ so poll() does not scan every line.
  word waiting_mask() const noexcept { return waiting_; }
  void set_waiter(unsigned line, waiter* w) noexcept {
    waiters_[line] = w;
    waiting_ |= word{1} << line;
  }
  void clear_waiter(unsigned line) noexcept {
    waiters_[line] = nullptr;
    waiting_ &= ~(word{1} << line);
  }

  executor* ex_;
  std::atomic<word> pending_{0};
  word latched_ = 0;
  waiter* waiters_[max_lines]{};
  word waiting_ = 0;
  std::uint64_t stats_polls_ = 0;
};
static_assert(std::atomic<interrupt_word>::is_always_lock_free);

// `Gate::open(line)` opens a line that the machine's handler shut, and leaves an open one
// open. The interrupt may come before it returns.
template <class Gate>
concept interrupt_gate = requires(unsigned line) {
  { Gate::open(line) } noexcept;
};
// For a machine whose handler shuts nothing.
struct no_gate {
  static void open(unsigned) noexcept {}
};

// An interrupt source whose wait opens its line. A machine that shuts lines names its own
// for its programs: `cortex_m::interrupt_source`.
template <interrupt_gate Gate>
class basic_interrupt_source : public interrupt_sink {
public:
  explicit basic_interrupt_source(executor& ex) noexcept : interrupt_sink(ex) {}

  // What `wait` returns.
  class awaiter : public line_wait {
  public:
    using line_wait::line_wait;
    bool await_suspend(std::coroutine_handle<> waiting) noexcept {
      if (!line_wait::await_suspend(waiting))
        return false;
#ifdef VTR_DEBUG_CHECKS
      static_cast<basic_interrupt_source&>(this->source()).count_wait(this->line());
#endif
      Gate::open(this->line()); // last: the interrupt finds its waiter
      return true;
    }
  };

  // Completes once `line` has been raised (since the previous wait on it). A wait that goes
  // to sleep opens the line. One that completes at once, or is canceled before it sleeps,
  // does not: the interrupt that it reports is not served yet. So serve the device before
  // the next wait, or it interrupts again at once, for ever; under VTR_DEBUG_CHECKS that
  // panics after max_raised_in_a_row times. A line raised and not yet polled is opened too:
  // one interrupt may come with nothing left to serve.
  awaiter wait(unsigned line, io::cancel_token token = {}) noexcept { return {*this, line, token}; }

#ifdef VTR_DEBUG_CHECKS
  static constexpr std::uint32_t max_raised_in_a_row = 100'000;
  bool poll() noexcept {
    const word raised = pending_word().load(std::memory_order_relaxed);
    for (unsigned line = 0; line < max_lines; ++line)
      if ((raised >> line & 1) == 0)
        waits_[line] = 0;
    return interrupt_sink::poll();
  }

private:
  void count_wait(unsigned line) noexcept {
    if (std::same_as<Gate, no_gate> || ++waits_[line] <= max_raised_in_a_row)
      return;
    char message[] = "interrupt line 00: raised at every poll; is its device served?";
    message[15] = static_cast<char>('0' + line / 10);
    message[16] = static_cast<char>('0' + line % 10);
    panic(message);
  }
  std::uint32_t waits_[max_lines]{}; // that slept, since a poll found the line quiet
#endif
};

// The source of a machine whose handler shuts no line. A class, so that it can be declared
// without this header.
class interrupt_source : public basic_interrupt_source<no_gate> {
public:
  using basic_interrupt_source::basic_interrupt_source;
};

} // namespace vtr::exec

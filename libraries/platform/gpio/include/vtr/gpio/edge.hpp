// Edge interrupts of a GPIO pin as an awaitable (decision 0088).
//
// An armed pin latches every edge it was armed for. wait_edge() completes with the edges
// seen since the previous completion and how many times the driver observed them, so an
// edge that comes between two waits is not lost and a burst coalesces into one
// completion. `count` is the number of observations the driver delivered (each poll that
// found the pin's status bit set), at least 1: hardware latches a bit, it does not count
// edges, so two edges between polls are one observation.
//
// How a driver uses it: its interrupt handler only raises its exec::interrupt_source line
// (or nothing, for a polled bank). Its poll() reads and acknowledges the bank's status,
// calls deliver() on the latch of each pin with an edge, then service() on each latch,
// which resumes a waiter that has something to report. Completions therefore come from
// the driver's poll, never from the interrupt handler. An edge already latched when
// wait_edge is awaited completes it at once, without suspending.
//
// What is held across co_await: the awaiter is an intrusive registration in the latch
// (one pointer) and in the cancel token; its destructor removes both, so a waiter
// destroyed while suspended leaves nothing behind. No lock, no interrupt mask, no borrowed
// view of a register.
#pragma once

#include <coroutine>
#include <cstdint>
#include <vtr/gpio/gpio.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::gpio {

enum class edge : std::uint8_t { none = 0, rising = 1, falling = 2, both = 3 };
constexpr edge operator|(edge a, edge b) noexcept {
  return static_cast<edge>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}
constexpr edge operator&(edge a, edge b) noexcept {
  return static_cast<edge>(static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
}

struct edge_event {
  edge seen = edge::none;  // which edges were latched (both, if both kinds came)
  std::uint32_t count = 0; // observations folded into this completion, at least 1
  friend constexpr bool operator==(const edge_event&, const edge_event&) = default;
};

class edge_awaiter;

// One pin's latched edges and its waiter. Single core: the driver's poll and the waiting
// task run on the same core; the interrupt handler never touches it.
class edge_latch {
public:
  edge_latch() noexcept = default;
  edge_latch(const edge_latch&) = delete;
  edge_latch& operator=(const edge_latch&) = delete;
  inline ~edge_latch();

  // Arms the latch for `e` and discards anything latched before (an edge from before the
  // arm is not reported). The driver enables the hardware's detection for `e` and clears
  // its status first. edge::none is disarm().
  inline void arm(edge e) noexcept;
  // Stops latching; a waiter completes with error::disarmed at the next service().
  inline void disarm() noexcept;
  // Ends the wait under way with `why` at the next service(), for a driver whose hardware
  // failed; the latch stays armed. An edge already latched is reported instead, a cancel is
  // not, and nothing happens when nobody waits: a later wait is not ended.
  inline void end(error why) noexcept;
  [[nodiscard]] edge armed() const noexcept { return armed_; }

  // The driver saw edges `e` on the pin (from its status register): recorded if armed for
  // them, else ignored.
  void deliver(edge e) noexcept {
    const edge kept = e & armed_;
    if (kept == edge::none)
      return;
    seen_ = seen_ | kept;
    if (count_ != UINT32_MAX)
      ++count_;
  }
  // Resumes the waiter if it has something to report: edges, a cancel, a disarm, an end.
  // True if it resumed one. Called from the driver's poll().
  inline bool service() noexcept;

  [[nodiscard]] bool pending() const noexcept { return count_ != 0; }
  [[nodiscard]] bool waiting() const noexcept { return waiter_ != nullptr; }

private:
  friend class edge_awaiter;
  edge_event take() noexcept {
    const edge_event ev{seen_, count_};
    seen_ = edge::none;
    count_ = 0;
    return ev;
  }
  edge armed_ = edge::none;
  edge seen_ = edge::none;
  std::uint32_t count_ = 0;
  bool ended_ = false; // the waiter's result_ holds the error it ends with
  edge_awaiter* waiter_ = nullptr;
};

// Who is called when an edge wait ends, in place of a coroutine: the base of an awaiter that
// is made of edge waits, as button's is.
struct edge_callback {
  void (*told)(edge_callback* self) noexcept;
};

// The awaiter wait_edge() returns. Not copyable or movable: await it where it is made.
class edge_awaiter : io::cancel_registration {
public:
  edge_awaiter(edge_latch& l, io::cancel_token t) noexcept : latch_(&l), token_(t) {}
  edge_awaiter(const edge_awaiter&) = delete;
  edge_awaiter& operator=(const edge_awaiter&) = delete;
  ~edge_awaiter() {
    unregister();
    if (latch_ != nullptr && latch_->waiter_ == this)
      latch_->waiter_ = nullptr; // abandoned: the latch keeps its edges for the next wait
  }

  bool await_ready() noexcept {
    if (token_.requested())
      return finish(std::unexpected(error::canceled));
    if (latch_->waiter_ != nullptr)
      return finish(std::unexpected(error::busy));
    if (latch_->armed_ == edge::none)
      return finish(std::unexpected(error::not_armed));
    if (latch_->pending())
      return finish(latch_->take());
    return false;
  }
  void await_suspend(std::coroutine_handle<> h) noexcept {
    waiter_ = h;
    enter();
  }
  // In place of await_suspend, after await_ready said no: `who` is called where a task would
  // be resumed, and takes the result with await_resume. It may destroy this awaiter.
  void await_call(edge_callback& who) noexcept {
    callback_ = &who;
    calls_ = true;
    enter();
  }
  result<edge_event> await_resume() noexcept {
    unregister();
    return result_;
  }

private:
  friend class edge_latch;
  bool finish(result<edge_event> r) noexcept {
    result_ = r;
    return true;
  }
  void enter() noexcept {
    latch_->waiter_ = this;
    latch_->ended_ = false;
    token_.register_callback(*this, &on_cancel);
  }
  // Runs inside request_cancel(): only marks; the driver's next service() resumes.
  static void on_cancel(io::cancel_registration* r) noexcept {
    static_cast<edge_awaiter*>(r)->cancel_requested_ = true;
  }

  edge_latch* latch_;
  io::cancel_token token_;
  union {
    std::coroutine_handle<> waiter_{};
    edge_callback* callback_; // when calls_
  };
  result<edge_event> result_{std::unexpected(error::fault)};
  bool cancel_requested_ = false;
  bool calls_ = false;
};

inline edge_latch::~edge_latch() {
  if (waiter_ != nullptr)
    waiter_->latch_ = nullptr;
}

inline void edge_latch::arm(edge e) noexcept {
  if (e == edge::none) {
    disarm();
    return;
  }
  armed_ = e;
  seen_ = edge::none;
  count_ = 0;
}

inline void edge_latch::disarm() noexcept {
  armed_ = edge::none;
  seen_ = edge::none;
  count_ = 0;
  end(error::disarmed);
}

inline void edge_latch::end(error why) noexcept {
  if (waiter_ == nullptr || pending())
    return;
  waiter_->result_ = std::unexpected(why);
  ended_ = true;
}

inline bool edge_latch::service() noexcept {
  edge_awaiter* w = waiter_;
  if (w == nullptr)
    return false;
  // An end comes before a cancel: who set a time limit has to hear that the pin is gone.
  if (!ended_) {
    if (w->cancel_requested_)
      w->result_ = std::unexpected(error::canceled);
    else if (pending())
      w->result_ = take();
    else
      return false;
  }
  waiter_ = nullptr;
  ended_ = false;
  if (w->calls_)
    w->callback_->told(w->callback_);
  else
    w->waiter_.resume();
  return true;
}

// A pin whose edges can be awaited.
//  arm(e): latch edges e from now (earlier ones discarded); unsupported when the pin
//    cannot detect them.
//  disarm(): stop; a waiter completes with disarmed.
//  wait_edge(token): an edge_awaiter, which gives the edges since the last completion (see the
//    top of this file); not_armed on a disarmed pin, busy while another task waits, canceled
//    on the token.
template <class P>
concept edge_input = digital_input<P> && requires(P& p, edge e, io::cancel_token t) {
  { p.arm(e) } noexcept -> std::same_as<result<void>>;
  { p.disarm() } noexcept;
  { p.wait_edge(t) } -> std::same_as<edge_awaiter>;
};

} // namespace vtr::gpio

// A wait for a pin to be at a level (decision 0088's proposed level_input), once, through the
// controller's level interrupt: for a device that holds its line until it is served, where
// an edge could be missed.
//
//   level_input            the concept: wait_level(level, token)
//   level_awaiter<Bank>    the awaiter a driver's wait_level returns
//   level_waiters<Bank>    the bank's waiters: one pointer, a list through the awaiters
//
// The pin's level interrupt is enabled only while a task waits, so a level that stays does
// not interrupt again and again. A level is not latched: the wait completes when the
// driver's poll() finds the pin at the level, so a pulse shorter than the time to that poll
// may pass unseen (arm an edge for those). No edges need to be armed.
//
// How a driver uses it: the bank holds a level_waiters<Bank>, is a friend to
// level_awaiter<Bank>, and has these members, which may be private:
//   gpio::level_waiters<Bank>& level_waits();
//   gpio::result<bool> level_now(pin);    // the pin's level, or why it cannot be waited for
//   void begin_level_wait(pin, level);    // enables the interrupt; a pin already at the
//                                         // level must interrupt at once
//   void end_level_wait(pin);             // disables it and clears what it left
// The waiter is in the list before begin_level_wait and out of it before end_level_wait.
// Its poll() settles the waiters whose level it finds, with the interrupt off before its
// line is rearmed, then calls service(). A pin given back while a task waits: the driver
// settles the waiter with `disarmed` and calls end_level_wait then, since the pin's next
// owner may wait before the next poll(), and that wait's interrupt is left alone when the
// settled waiter goes. Single core: the interrupt handler touches none of this.
#pragma once

#include <coroutine>
#include <cstdint>
#include <vtr/gpio/gpio.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>

namespace vtr::gpio {

template <class Bank>
class level_waiters;

// The awaiter of wait_level: completes at once if the pin is at `level`. Neither copied nor
// moved: await it where it is made. Its destructor ends the wait and turns the interrupt
// off; the bank must outlive it.
template <class Bank>
class level_awaiter : io::cancel_registration {
public:
  level_awaiter(Bank& bank, std::uint32_t pin, bool level, io::cancel_token token) noexcept
      : bank_(&bank), pin_(pin), level_(level), token_(token) {}
  level_awaiter(const level_awaiter&) = delete;
  level_awaiter& operator=(const level_awaiter&) = delete;
  ~level_awaiter() {
    unregister();
    if (bank_->level_waits().remove(*this))
      end();
  }

  bool await_ready() noexcept {
    if (token_.requested())
      return result_ = std::unexpected(error::canceled), true;
    if (bank_->level_waits().find(pin_) != nullptr)
      return result_ = std::unexpected(error::busy), true;
    const result<bool> now = bank_->level_now(pin_);
    if (!now)
      return result_ = std::unexpected(now.error()), true;
    if (*now == level_)
      return result_ = {}, true;
    return false;
  }
  void await_suspend(std::coroutine_handle<> waiter) noexcept {
    waiter_ = waiter;
    bank_->level_waits().add(*this);
    bank_->begin_level_wait(pin_, level_);
    token_.register_callback(*this, &on_cancel);
  }
  result<void> await_resume() noexcept {
    unregister();
    return result_;
  }

  // The driver's side. The level waited for, and the wait's outcome, which the next
  // service() resumes it with: the first one counts.
  [[nodiscard]] bool level() const noexcept { return level_; }
  void settle(result<void> outcome) noexcept {
    if (!settled_)
      result_ = outcome;
    settled_ = true;
  }

private:
  friend class level_waiters<Bank>;
  // Runs inside request_cancel(): only marks; the next service() resumes.
  static void on_cancel(io::cancel_registration* r) noexcept {
    static_cast<level_awaiter*>(r)->cancel_requested_ = true;
  }
  // Out of the list: the interrupt off, unless the pin's next owner waits with it.
  void end() noexcept {
    if (bank_->level_waits().find(pin_) == nullptr)
      bank_->end_level_wait(pin_);
  }

  Bank* bank_;
  level_awaiter* next_ = nullptr; // the next waiter in the bank's list, while in it
  std::uint32_t pin_;
  bool level_;
  bool cancel_requested_ = false; // set by on_cancel; wins over the level, not over an error
  bool settled_ = false;          // result_ holds the outcome
  io::cancel_token token_;
  std::coroutine_handle<> waiter_{};
  result<void> result_{std::unexpected(error::fault)};
};

// The bank's suspended level waits: at most one a pin that is not settled.
template <class Bank>
class level_waiters {
public:
  level_waiters() noexcept = default;
  level_waiters(const level_waiters&) = delete;
  level_waiters& operator=(const level_waiters&) = delete;

  [[nodiscard]] bool empty() const noexcept { return head_ == nullptr; }
  // The pin's waiter whose outcome is still open, or null.
  [[nodiscard]] level_awaiter<Bank>* find(std::uint32_t pin) const noexcept {
    level_awaiter<Bank>* w = head_;
    while (w != nullptr && (w->pin_ != pin || w->settled_))
      w = w->next_;
    return w;
  }
  // Resumes every waiter that is canceled or settled, its interrupt off first. True if it
  // resumed one. From the driver's poll().
  bool service() noexcept {
    bool any = false;
    // From the head after each: the resumed task may end or start waits.
    for (level_awaiter<Bank>* w = head_; w != nullptr;) {
      if (!w->cancel_requested_ && !w->settled_) {
        w = w->next_;
        continue;
      }
      if (w->cancel_requested_ && (!w->settled_ || w->result_))
        w->result_ = std::unexpected(error::canceled);
      (void)remove(*w);
      w->end();
      w->waiter_.resume();
      any = true;
      w = head_;
    }
    return any;
  }

private:
  friend class level_awaiter<Bank>;
  void add(level_awaiter<Bank>& w) noexcept {
    w.next_ = head_;
    head_ = &w;
  }
  // False if `w` is not in the list.
  bool remove(level_awaiter<Bank>& w) noexcept {
    for (level_awaiter<Bank>** at = &head_; *at != nullptr; at = &(*at)->next_)
      if (*at == &w) {
        *at = w.next_;
        return true;
      }
    return false;
  }
  level_awaiter<Bank>* head_ = nullptr;
};

// A pin whose level can be waited for: wait_level(level, token) completes once the pin is at
// `level`, at once if it is. canceled on the token; busy while another task waits on the
// pin's level; disarmed when the pin is given back while it waits; unsupported where the
// controller cannot wait for a level on the pin as it is (one that shares a status bit with
// armed edges); fault from the controller.
template <class P>
concept level_input = digital_input<P> && requires(P& p, bool level, io::cancel_token t) {
  { p.wait_level(level, t) } -> io::awaiter_of<result<void>>;
};

} // namespace vtr::gpio

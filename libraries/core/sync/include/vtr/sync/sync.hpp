// Asynchronous synchronization for one core (decision 0016): event, semaphore, mutex and
// bounded channel. Waiters are intrusive nodes in the awaiting frames; wakeups are posted to
// the executor, never resumed inline, so signaling from any context (including timer and
// cancellation callbacks) is safe. No atomics: these primitives never cross cores (the
// cross-core queues are separate types, in `vtr/sync/rings.hpp`).
//
// A primitive may be destroyed as soon as it has let every waiter go: a woken task that has
// not run yet does not read it any more. Destroying one that a task still waits for panics.
// The executor outlives them all.
#pragma once

#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/core/intrusive.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::sync {

struct waiter_hook : list_hook {};

// One suspended waiter, embedded in an awaiter.
struct waiter : waiter_hook, io::cancel_registration {
  // In its wait list; or, once granted, among the grants of a grant_list.
  [[nodiscard]] bool queued() const noexcept {
    return static_cast<const waiter_hook&>(*this).linked();
  }
  exec::schedule_node node{};
  exec::executor* ex = nullptr; // resumes it; set when it is queued
  // At most one of these, set when it is woken.
  bool granted = false;
  bool canceled = false;
};

// FIFO of waiters with cancellation: the building block of every primitive here.
class wait_list {
public:
  // For code generic over a wait queue (http::wait_queue, decision 0052), which may not
  // name this library.
  using waiter_type = waiter;
  explicit wait_list(exec::executor& ex) noexcept : ex_(&ex) {}
  wait_list(const wait_list&) = delete;
  ~wait_list() { VTR_ASSERT(list_.empty()); }
  [[nodiscard]] bool empty() const noexcept { return list_.empty(); }

  // Suspends `h` until granted or canceled. Returns false if `t` is already canceled
  // (the waiter is not queued; the caller should not suspend).
  bool enqueue(waiter& w, std::coroutine_handle<> h, io::cancel_token t) noexcept {
    if (t.requested()) {
      w.canceled = true;
      return false;
    }
    w.node.handle = h;
    w.ex = ex_;
    list_.push_back(w);
    t.register_callback(w, &on_cancel);
    return true;
  }
  // Grants and wakes the oldest waiter, and returns it (null if none). The waiter only
  // resumes from the executor, so the caller may still hand it something.
  waiter* wake_one() noexcept {
    waiter* w = list_.pop_front();
    if (!w)
      return nullptr;
    w->unregister();
    w->granted = true;
    ex_->post(w->node);
    return w;
  }
  void wake_all() noexcept {
    while (wake_one()) {
    }
  }
  // For awaiters destroyed before they ran (abandoned coroutine): still queued here, or
  // already woken and posted to the executor, whose node is taken back. The list of a woken
  // waiter may be gone.
  static void abandon(waiter& w) noexcept {
    w.unregister();
    if (w.queued())
      intrusive_list<waiter, waiter_hook>::erase(w);
    if (w.ex)
      w.ex->unpost(w.node);
  }
  // Woken (granted or canceled) and not yet resumed.
  [[nodiscard]] static bool woken_not_run(const waiter& w) noexcept { return w.node.queued(); }

private:
  static void on_cancel(io::cancel_registration* r) noexcept {
    auto* w = static_cast<waiter*>(r);
    if (w->queued()) {
      intrusive_list<waiter, waiter_hook>::erase(*w);
      w->canceled = true;
      w->ex->post(w->node);
    }
  }
  exec::executor* ex_;
  intrusive_list<waiter, waiter_hook> list_;
};

// A wait list whose grants carry something (a unit, a value) that goes back when the waiter
// is destroyed before it takes it. It keeps the granted waiters linked until their awaiters
// end; destroyed first, it unlinks them, and what they were given has nowhere to go back to.
class grant_list : public wait_list {
public:
  using wait_list::wait_list;
  ~grant_list() {
    while (granted_.pop_front()) {
    }
  }
  waiter* wake_one() noexcept {
    waiter* w = wait_list::wake_one();
    if (w)
      granted_.push_back(*w);
    return w;
  }
  // Whether a granted waiter's awaiter has not ended.
  [[nodiscard]] bool granting() const noexcept { return !granted_.empty(); }
  // For the destructor of a waiter's awaiter, before abandon(): what the waiter was granted
  // goes back to the owner, which is still there.
  [[nodiscard]] static bool returns_grant(const waiter& ended) noexcept {
    return ended.granted && ended.queued() && woken_not_run(ended);
  }

private:
  intrusive_list<waiter, waiter_hook> granted_;
};

// dropped_result: an answer that must not be dropped lies in its awaiter, and the await gives
// a reference to it. GCC 14 warns about `co_await x;` only then, not when the await gives a
// value, whether [[nodiscard]] or not. A result kept with `auto&&` dangles. Such an awaiter
// declares `warns_dropped_result`, so that with VTR_ASYNC_FRAMES the promise's wrapper around
// it warns too (coro's async_frame.hpp).

// Base for awaiters that queue a waiter.
struct wait_awaiter_base {
  waiter w;
  wait_awaiter_base() = default;
  wait_awaiter_base(const wait_awaiter_base&) = delete;
  ~wait_awaiter_base() { wait_list::abandon(w); }
};

// ---------------------------------------------------------------------------------------
// Manual-reset event.
class event {
public:
  explicit event(exec::executor& ex) noexcept : waiters_(ex) {}
  [[nodiscard]] bool is_set() const noexcept { return set_; }
  void set() noexcept {
    set_ = true;
    waiters_.wake_all();
  }
  void reset() noexcept { set_ = false; }

  struct awaiter : wait_awaiter_base {
    event* e;
    io::cancel_token t;
    awaiter(event* ev, io::cancel_token tok) noexcept : e(ev), t(tok) {}
    bool await_ready() const noexcept { return e->set_; }
    bool await_suspend(std::coroutine_handle<> h) noexcept { return e->waiters_.enqueue(w, h, t); }
    io::result<void> await_resume() noexcept {
      if (w.canceled) // whatever has become of the event since, which may be gone
        return std::unexpected(io::error::canceled);
      return {};
    }
  };
  // Result: success (the event was set) or error::canceled (the wait was called off first;
  // the event may have been set since: is_set()).
  awaiter wait(io::cancel_token t = {}) noexcept { return {this, t}; }

private:
  wait_list waiters_;
  bool set_ = false;
};

// ---------------------------------------------------------------------------------------
// Counting semaphore with FIFO handoff (a release goes to the oldest waiter).
class semaphore {
public:
  semaphore(exec::executor& ex, std::size_t initial) noexcept : waiters_(ex), count_(initial) {}
  [[nodiscard]] std::size_t available() const noexcept { return count_; }

  bool try_acquire() noexcept {
    if (count_ == 0 || !waiters_.empty())
      return false;
    --count_;
    return true;
  }
  void release(std::size_t n = 1) noexcept {
    while (n && waiters_.wake_one())
      --n; // handed directly to a waiter
    count_ += n;
  }

  struct awaiter : wait_awaiter_base {
    semaphore* s;
    io::cancel_token t;
    awaiter(semaphore* sem, io::cancel_token tok) noexcept : s(sem), t(tok) {}
    awaiter(awaiter&&) = delete;
    // A unit handed to this waiter that its coroutine will never take passes on (to the
    // next waiter, or back to the count), so a destroyed waiter cannot leak it. With the
    // semaphore gone it goes too.
    ~awaiter() {
      if (grant_list::returns_grant(w))
        s->release();
    }
    bool await_ready() noexcept { return s->try_acquire(); }
    bool await_suspend(std::coroutine_handle<> h) noexcept { return s->waiters_.enqueue(w, h, t); }
    io::result<void> await_resume() noexcept {
      if (w.canceled)
        return std::unexpected(io::error::canceled);
      return {};
    }
    // After the await: whether a unit is held of a semaphore that is still there. A granted
    // waiter stays linked until its awaiter ends, unless the semaphore goes first.
    [[nodiscard]] bool holds_unit() const noexcept {
      return !w.canceled && (!w.granted || w.queued());
    }
  };
  // Result: success (one unit acquired) or error::canceled (nothing acquired). take() below
  // gives the unit back by itself.
  awaiter acquire(io::cancel_token t = {}) noexcept { return {this, t}; }

  // One unit, which goes back when the turn ends. The semaphore outlives it.
  class [[nodiscard]] turn {
  public:
    turn() noexcept = default;
    explicit turn(semaphore* of) noexcept : of_(of) {} // for a unit that is held already
    turn(turn&& other) noexcept : of_(std::exchange(other.of_, nullptr)) {}
    turn& operator=(turn&& other) noexcept {
      if (this != &other) {
        end();
        of_ = std::exchange(other.of_, nullptr);
      }
      return *this;
    }
    ~turn() { end(); }
    void end() noexcept {
      if (of_)
        std::exchange(of_, nullptr)->release();
    }
    // Whether it holds a unit; by the second name io::within and exec::first_answer ask.
    explicit operator bool() const noexcept { return of_ != nullptr; }
    [[nodiscard]] bool has_value() const noexcept { return of_ != nullptr; }

  private:
    semaphore* of_ = nullptr;
  };

  // What `take` returns.
  struct take_awaiter {
    awaiter inner;
    turn mine; // here, so that the await gives a reference (dropped_result)
    static constexpr bool warns_dropped_result = true; // dropped_result
    bool await_ready() noexcept { return inner.await_ready(); }
    bool await_suspend(std::coroutine_handle<> waiting) noexcept {
      return inner.await_suspend(waiting);
    }
    [[gnu::warn_unused_result]] turn&& await_resume() noexcept {
      if (inner.holds_unit())
        mine = turn(inner.s);
      return std::move(mine);
    }
  };
  // `const auto turn = co_await site.take(stop);`: waits for a unit and holds it until `turn`
  // ends. False if `stop` came first, and if the semaphore was destroyed between the grant
  // and this task's turn to run. Give it a name, and not `auto&&`: a turn without one ends
  // in the same statement, about which GCC and Clang warn.
  take_awaiter take(io::cancel_token stop = {}) noexcept { return {acquire(stop), turn()}; }

private:
  friend class mutex; // asks whether a unit is being handed on
  grant_list waiters_;
  std::size_t count_;
};

// ---------------------------------------------------------------------------------------
// Asynchronous mutex (may be held across co_await, unlike an ordinary mutex). It outlives its
// guards: destroying it while one holds it panics.
class mutex {
public:
  explicit mutex(exec::executor& ex) noexcept : sem_(ex, 1) {}
  mutex(const mutex&) = delete;
  ~mutex() {
    if (locked() && !sem_.waiters_.granting()) // a task it was handed to gets an empty guard
      vtr::panic("a sync::mutex was destroyed while it was locked");
  }

  // Holds the mutex until it is unlocked or destroyed.
  class [[nodiscard]] guard {
  public:
    guard() noexcept = default;
    explicit guard(mutex* m) noexcept : m_(m) {}
    guard(guard&& o) noexcept : m_(std::exchange(o.m_, nullptr)) {}
    guard& operator=(guard&& o) noexcept {
      if (this != &o) {
        unlock();
        m_ = std::exchange(o.m_, nullptr);
      }
      return *this;
    }
    ~guard() { unlock(); }
    void unlock() noexcept {
      if (m_)
        std::exchange(m_, nullptr)->sem_.release();
    }
    [[nodiscard]] bool owns_lock() const noexcept { return m_ != nullptr; }
    explicit operator bool() const noexcept { return m_ != nullptr; }
    [[nodiscard]] bool has_value() const noexcept { return m_ != nullptr; } // for io::within

  private:
    mutex* m_ = nullptr;
  };

  struct awaiter {
    semaphore::awaiter inner;
    mutex* m;
    guard mine; // here, so that the await gives a reference (dropped_result)
    static constexpr bool warns_dropped_result = true; // dropped_result
    bool await_ready() noexcept { return inner.await_ready(); }
    bool await_suspend(std::coroutine_handle<> h) noexcept { return inner.await_suspend(h); }
    [[gnu::warn_unused_result]] guard&& await_resume() noexcept {
      if (inner.holds_unit())
        mine = guard(m);
      return std::move(mine);
    }
  };
  // `const auto mine = co_await m.lock(stop);`: waits for the mutex and holds it until `mine`
  // ends. An empty guard, which is false, if `stop` came first, and if the mutex was
  // destroyed after it was handed to this task and before the task ran. Give it a name, and
  // not `auto&&`: a guard without one unlocks in the same statement, about which GCC and
  // Clang warn.
  awaiter lock(io::cancel_token stop = {}) noexcept { return {sem_.acquire(stop), this, guard()}; }
  [[nodiscard]] bool locked() const noexcept { return sem_.available() == 0; }

private:
  semaphore sem_;
};

// ---------------------------------------------------------------------------------------
// What channel::try_send did with the value.
enum class send_outcome : std::uint8_t {
  sent,   // it is in the channel, or with a receiver that waited
  full,   // no room now; the value is still the caller's
  closed, // never again; the value is still the caller's
};

// Bounded FIFO channel. send() waits while full; receive() waits while empty and returns
// nullopt once the channel is closed and drained.
//
// Waiters are served by handoff, in FIFO order: a receive that frees a slot moves the
// oldest waiting sender's value into it, and a send to an empty channel with receivers
// waiting gives its value to the oldest of them. So senders wait only while the channel is
// full, receivers only while it is empty, and nothing arriving later (a `try_send`,
// `try_receive` or new awaiter) can take what a woken waiter was given.
template <class T, std::size_t N>
class channel {
  static_assert(N > 0);
  static_assert(!std::is_const_v<T>);
  static_assert(std::is_nothrow_move_constructible_v<T>,
                "a channel moves its values between tasks, so their move must be noexcept");
  struct send_waiter : waiter {
    T* value = nullptr;
    bool sent = false;
  };
  struct receive_waiter : waiter {
    std::optional<T>* out = nullptr;
  };

public:
  explicit channel(exec::executor& ex) noexcept : senders_(ex), receivers_(ex) {}
  ~channel() {
    while (count_)
      pop();
  }

  [[nodiscard]] std::size_t size() const noexcept { return count_; }
  [[nodiscard]] bool closed() const noexcept { return closed_; }
  // Values that a `try_send` or `send` put in and nobody will receive: each was handed to a
  // receiver whose coroutine was then destroyed before it ran, and found the channel full.
  [[nodiscard]] std::uint32_t lost() const noexcept { return lost_; }

  // Closing wakes everyone; pending sends fail, receives drain what is left.
  void close() noexcept {
    closed_ = true;
    senders_.wake_all();
    receivers_.wake_all();
  }

  // Moves from `value` only when it says `sent`: after `full` the same one may be tried
  // again, and `closed` will not change.
  [[nodiscard]] send_outcome try_send(T& value) noexcept {
    if (closed_)
      return send_outcome::closed;
    if (count_ == N)
      return send_outcome::full;
    deliver(std::move(value));
    return send_outcome::sent;
  }
  [[nodiscard]] send_outcome try_send(T&& value) noexcept { return try_send(value); }
  std::optional<T> try_receive() noexcept {
    if (count_ == 0)
      return std::nullopt;
    T v = pop();
    if (waiter* w = senders_.wake_one()) { // refill the slot from the oldest sender
      auto* s = static_cast<send_waiter*>(w);
      push(std::move(*s->value));
      s->sent = true;
    }
    return v;
  }

  // Result: success (the value is in the channel or with a receiver), error::closed or
  // error::canceled (the value was not sent). `Held` is a T that the awaiter holds, or a T&:
  // the caller's own, which it moves from only when it is sent.
  template <class Held>
  struct [[nodiscard]] basic_send_awaiter {
    send_waiter entry; // in the channel's list while it waits
    channel* into;
    Held value;
    io::cancel_token stop;
    io::result<void> result; // here, so that the await gives a reference (dropped_result)
    static constexpr bool warns_dropped_result = true; // dropped_result
    basic_send_awaiter(channel* ch, Held&& what, io::cancel_token until) noexcept
        : into(ch), value(static_cast<Held&&>(what)), stop(until) {}
    basic_send_awaiter(const basic_send_awaiter&) = delete;
    ~basic_send_awaiter() { wait_list::abandon(entry); }
    bool await_ready() noexcept {
      if (into->closed_)
        return true;
      if (into->count_ < N) { // no sender waits while there is room
        into->deliver(std::move(value));
        entry.sent = true;
        return true;
      }
      return false;
    }
    bool await_suspend(std::coroutine_handle<> task) noexcept {
      entry.value = __builtin_addressof(value);
      return into->senders_.enqueue(entry, task, stop);
    }
    [[gnu::warn_unused_result]] io::result<void>&& await_resume() noexcept {
      if (!entry.sent)
        result = std::unexpected(entry.canceled ? io::error::canceled : io::error::closed);
      return std::move(result);
    }
  };
  using send_awaiter = basic_send_awaiter<T>;
  using lvalue_send_awaiter = basic_send_awaiter<T&>;
  // Moves from `value` only when it is sent, as try_send does: with any other answer it is
  // still the caller's. It must stay where it is until the await ends. To keep it in any
  // case, send a copy: `send(T(value))`.
  // GCC and Clang warn when the answer is not looked at. Where it does not matter, write
  // `std::ignore = co_await c.send(v);`: a cast to void does not silence GCC.
  lvalue_send_awaiter send(T& value, io::cancel_token stop = {}) noexcept {
    return {this, value, stop};
  }
  // A value of the call's own, which goes with it when it is not sent.
  send_awaiter send(T&& value, io::cancel_token stop = {}) noexcept {
    return {this, std::move(value), stop};
  }

  struct receive_awaiter {
    receive_waiter w;
    channel* c;
    io::cancel_token t;
    std::optional<T> out;
    receive_awaiter(channel* ch, io::cancel_token tok) noexcept : c(ch), t(tok) {}
    receive_awaiter(const receive_awaiter&) = delete;
    // A value handed to this receiver that its coroutine will never take goes to the next
    // receiver, or back to the front of the channel (it was the oldest). If the channel has
    // filled since, it is destroyed and counted (`lost()`); if the channel is gone, it goes
    // with this awaiter.
    ~receive_awaiter() {
      const bool given = grant_list::returns_grant(w) && out.has_value();
      wait_list::abandon(w);
      if (given)
        c->give_back(std::move(*out));
    }
    bool await_ready() noexcept {
      if (c->count_ > 0) { // no receiver waits while there are values
        out = c->try_receive();
        return true;
      }
      return c->closed_;
    }
    bool await_suspend(std::coroutine_handle<> h) noexcept {
      w.out = &out;
      return c->receivers_.enqueue(w, h, t);
    }
    // nullopt: closed and empty, or canceled (check the token to tell them apart).
    std::optional<T> await_resume() noexcept { return std::move(out); }
  };
  receive_awaiter receive(io::cancel_token t = {}) noexcept { return {this, t}; }

private:
  // With room in the channel: to the oldest waiting receiver (there are any only when the
  // channel is empty), else into the ring.
  void deliver(T&& v) noexcept {
    if (waiter* w = receivers_.wake_one())
      *static_cast<receive_waiter*>(w)->out = std::move(v);
    else
      push(std::move(v));
  }
  void push(T v) noexcept {
    ::new (static_cast<void*>(slot(tail_))) T(std::move(v));
    tail_ = (tail_ + 1) % N;
    ++count_;
  }
  void give_back(T&& v) noexcept {
    if (waiter* w = receivers_.wake_one()) {
      *static_cast<receive_waiter*>(w)->out = std::move(v);
      return;
    }
    if (count_ == N) { // full since: destroyed here
      ++lost_;
      return;
    }
    head_ = (head_ + N - 1) % N;
    ::new (static_cast<void*>(slot(head_))) T(std::move(v));
    ++count_;
  }
  T pop() noexcept {
    T* p = std::launder(slot(head_));
    T v = std::move(*p);
    p->~T();
    head_ = (head_ + 1) % N;
    --count_;
    return v;
  }
  T* slot(std::size_t i) noexcept { return reinterpret_cast<T*>(storage_ + i * sizeof(T)); }

  wait_list senders_;
  grant_list receivers_;
  alignas(T) std::byte storage_[sizeof(T) * N];
  std::size_t head_ = 0, tail_ = 0, count_ = 0;
  std::uint32_t lost_ = 0; // counted by give_back
  bool closed_ = false;
};

} // namespace vtr::sync

// Asynchronous synchronization for one core (decision 0016): event, semaphore, mutex and
// bounded channel. Waiters are intrusive nodes in the awaiting frames; wakeups are posted to
// the executor, never resumed inline, so signaling from any context (including timer and
// cancellation callbacks) is safe. No atomics: these primitives never cross cores (the
// cross-core queues are separate types, in `vtr/sync/rings.hpp`).
#pragma once

#include <cstddef>
#include <new>
#include <optional>
#include <utility>
#include <vtr/core/intrusive.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::sync {

class wait_list;

struct waiter_hook : list_hook {};

// One suspended waiter, embedded in an awaiter.
struct waiter : waiter_hook, io::cancel_registration {
  [[nodiscard]] bool queued() const noexcept {
    return static_cast<const waiter_hook&>(*this).linked();
  }
  exec::schedule_node node{};
  wait_list* owner = nullptr;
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
    w.owner = this;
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
  // already woken and posted to the executor, whose node is taken back.
  static void abandon(waiter& w) noexcept {
    w.unregister();
    if (w.queued())
      intrusive_list<waiter, waiter_hook>::erase(w);
    if (w.owner)
      w.owner->ex_->unpost(w.node);
  }
  // Woken (granted or canceled) and not yet resumed.
  [[nodiscard]] static bool woken_not_run(const waiter& w) noexcept { return w.node.queued(); }

private:
  static void on_cancel(io::cancel_registration* r) noexcept {
    auto* w = static_cast<waiter*>(r);
    if (w->queued()) {
      intrusive_list<waiter, waiter_hook>::erase(*w);
      w->canceled = true;
      w->owner->ex_->post(w->node);
    }
  }
  exec::executor* ex_;
  intrusive_list<waiter, waiter_hook> list_;
};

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
      if (w.canceled && !e->set_)
        return std::unexpected(io::error::canceled);
      return {};
    }
  };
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
    // next waiter, or back to the count), so a destroyed waiter cannot leak it.
    ~awaiter() {
      if (w.granted && wait_list::woken_not_run(w))
        s->release();
    }
    bool await_ready() noexcept { return s->try_acquire(); }
    bool await_suspend(std::coroutine_handle<> h) noexcept { return s->waiters_.enqueue(w, h, t); }
    io::result<void> await_resume() noexcept {
      if (w.canceled)
        return std::unexpected(io::error::canceled);
      return {};
    }
  };
  // Result: success (one unit acquired) or error::canceled (nothing acquired).
  awaiter acquire(io::cancel_token t = {}) noexcept { return {this, t}; }

private:
  wait_list waiters_;
  std::size_t count_;
};

// ---------------------------------------------------------------------------------------
// Asynchronous mutex (may be held across co_await, unlike an ordinary mutex).
class mutex {
public:
  explicit mutex(exec::executor& ex) noexcept : sem_(ex, 1) {}

  class guard {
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

  private:
    mutex* m_ = nullptr;
  };

  struct awaiter {
    semaphore::awaiter inner;
    mutex* m;
    bool await_ready() noexcept { return inner.await_ready(); }
    bool await_suspend(std::coroutine_handle<> h) noexcept { return inner.await_suspend(h); }
    guard await_resume() noexcept {
      (void)inner.await_resume();
      return guard(m);
    }
  };
  awaiter lock() noexcept { return {sem_.acquire(), this}; }
  [[nodiscard]] bool locked() const noexcept { return sem_.available() == 0; }

private:
  semaphore sem_;
};

// ---------------------------------------------------------------------------------------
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

  // Closing wakes everyone; pending sends fail, receives drain what is left.
  void close() noexcept {
    closed_ = true;
    senders_.wake_all();
    receivers_.wake_all();
  }

  // False if closed or full (`v` is then dropped).
  bool try_send(T v) noexcept {
    if (closed_ || count_ == N)
      return false;
    deliver(std::move(v));
    return true;
  }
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
  // error::canceled (the value was not sent).
  struct send_awaiter {
    send_waiter w;
    channel* c;
    T value;
    io::cancel_token t;
    send_awaiter(channel* ch, T v, io::cancel_token tok) noexcept
        : c(ch), value(std::move(v)), t(tok) {}
    send_awaiter(const send_awaiter&) = delete;
    ~send_awaiter() { wait_list::abandon(w); }
    bool await_ready() noexcept {
      if (c->closed_)
        return true;
      if (c->count_ < N) { // no sender waits while there is room
        c->deliver(std::move(value));
        w.sent = true;
        return true;
      }
      return false;
    }
    bool await_suspend(std::coroutine_handle<> h) noexcept {
      w.value = &value;
      return c->senders_.enqueue(w, h, t);
    }
    io::result<void> await_resume() noexcept {
      if (w.sent)
        return {};
      return std::unexpected(w.canceled ? io::error::canceled : io::error::closed);
    }
  };
  send_awaiter send(T v, io::cancel_token t = {}) noexcept { return {this, std::move(v), t}; }

  struct receive_awaiter {
    receive_waiter w;
    channel* c;
    io::cancel_token t;
    std::optional<T> out;
    receive_awaiter(channel* ch, io::cancel_token tok) noexcept : c(ch), t(tok) {}
    receive_awaiter(const receive_awaiter&) = delete;
    // A value handed to this receiver that its coroutine will never take goes to the next
    // receiver, or back to the front of the channel (it was the oldest); it is dropped
    // only if the channel has filled since and has no room.
    ~receive_awaiter() {
      const bool given = w.granted && wait_list::woken_not_run(w) && out.has_value();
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
    if (count_ == N)
      return; // full since: dropped (destroyed here)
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
  wait_list receivers_;
  alignas(T) std::byte storage_[sizeof(T) * N];
  std::size_t head_ = 0, tail_ = 0, count_ = 0;
  bool closed_ = false;
};

} // namespace vtr::sync

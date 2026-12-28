// How the loop's thread hears another thread (decision 0283): a coroutine that waits on a
// doorbell for as long as its owner lives, and calls the owner when it rings.
#pragma once

#if !__STDC_HOSTED__
#error "sync::mailbox and sync::workers need a system with threads. In an image, cores pass \
values through sync::mpsc_ring and sync::wake_flag (vtr/sync/rings.hpp)"
#endif

#include <concepts>
#include <type_traits>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/time/time.hpp>

namespace vtr::sync {

// What any thread rings, and one task waits for: iocp::doorbell, uring::doorbell,
// exec::program::doorbell. `wait()` gives something that is true, or has a `status` that is,
// when it rang. A doorbell of one that has no threads (a simulation) says so with a member
// `static constexpr bool without_threads = true`.
template <class B>
concept doorbell = std::is_nothrow_move_constructible_v<B> && requires(B& bell) {
  { bell.ring() } noexcept;
  bell.wait();
};
// What a program sleeps in, when another thread can wake it. `doorbell_for(machine)` is found
// beside the machine's doorbell: include <vtr/iocp/doorbell.hpp> or <vtr/uring/doorbell.hpp>.
template <class M>
concept wakeable = requires(M& machine) {
  { doorbell_for(machine) } -> doorbell;
};
// A machine with its loop: exec::program, a network of net::run.
template <class H>
concept wakeable_loop = wakeable<H> && requires(H& here) {
  { here.loop() } -> std::same_as<exec::executor&>;
};

namespace detail {

template <class Here>
exec::executor& loop_of(Here& here) noexcept {
  static_assert(!std::is_same_v<Here, exec::executor>,
                "sync: another thread cannot wake an executor alone. In exec::run name the type, "
                "[](exec::program& here): with auto& it is an executor. Otherwise give the ring "
                "or port that the loop sleeps in too");
  static_assert(wakeable_loop<Here> || std::is_same_v<Here, exec::executor>,
                "sync: another thread cannot wake this. Give an exec::program, the network of "
                "net::run, or an executor and its ring or port, with vtr/uring/doorbell.hpp or "
                "vtr/iocp/doorbell.hpp included");
  return here.loop();
}
template <class Machine>
auto bell_of(Machine& machine) {
  static_assert(wakeable<Machine>,
                "sync: another thread cannot wake this machine. For a ring or a port include "
                "vtr/uring/doorbell.hpp or vtr/iocp/doorbell.hpp");
  return doorbell_for(machine);
}

// On the loop's thread but for ring(). Its owner outlives it.
class listener {
public:
  // What the owner does, on the loop's thread.
  struct owner {
    void* self;
    void (*heard)(void* self) noexcept;    // after each ring, and now and then without one
    bool (*can_ring)(void* self) noexcept; // whether a ring can still bring something
  };
  // Throws: what making the doorbell throws; out_of_space for the coroutine's frame.
  template <class Machine>
  listener(exec::executor& ex, Machine& machine, owner whose)
      : whose_(whose), work_(listen(ex, bell_of(machine), *this)) {
    work_.handle().resume();
  }
  listener(const listener&) = delete;
  listener& operator=(const listener&) = delete;

  // Any thread, while the listener is there.
  void ring() noexcept { ring_(bell_); }
  // A simulation: what other threads would do is done on the loop.
  [[nodiscard]] bool without_threads() const noexcept { return without_threads_; }

private:
  template <class Bell>
  static task<void> listen(exec::executor& ex, Bell bell, listener& me) {
    me.bell_ = &bell;
    me.ring_ = [](void* rung) noexcept { static_cast<Bell*>(rung)->ring(); };
    if constexpr (requires { Bell::without_threads; })
      me.without_threads_ = Bell::without_threads;
    // A machine that knows all its bells then sees when nobody can ring any more.
    if constexpr (requires { bell.rung_by(me.whose_.self, me.whose_.can_ring); })
      bell.rung_by(me.whose_.self, me.whose_.can_ring);
    for (;;) {
      const auto answer = co_await bell.wait();
      if (!rang(answer)) // refused, for want of memory: look again soon
        (void)co_await ex.sleep_for(time::milliseconds(1));
      me.whose_.heard(me.whose_.self);
    }
  }
  template <class Answer>
  static bool rang(const Answer& answer) noexcept {
    if constexpr (requires { answer.status.has_value(); })
      return answer.status.has_value();
    else
      return static_cast<bool>(answer);
  }

  owner whose_;
  void* bell_ = nullptr; // in the coroutine's frame
  void (*ring_)(void*) noexcept = nullptr;
  bool without_threads_ = false;
  task<void> work_;
};

} // namespace detail
} // namespace vtr::sync

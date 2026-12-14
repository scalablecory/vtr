// Does Clang still elide an awaited callee's frame into its caller (HALO, CoroElide)
// once tasks propagate exceptions? A minimal task with vtr::task's shape: the promise
// keeps the exception through an out-of-line helper, the awaiter rethrows it. LEAF and
// LOOP choose, for the callee's and the caller's promise, whether unhandled_exception
// stores and returns (1) or traps (0).
//
//   clang++-20 -std=c++23 -O2 -DLEAF=1 -DLOOP=1 -c halo_probe.cpp -o x.o \
//     -Rpass=coro-elide -Rpass-missed=coro-elide
//   llvm-objdump-20 -d -r -C x.o | grep -c 'operator new'
//
// Observed (2026-12-14, clang 20.1.2, x86-64): LEAF=1 LOOP=0 elides `leaf` into `loop`
// (2 calls of operator new: the two ramps); LEAF=0 LOOP=1 and LEAF=1 LOOP=1 do not (3:
// one more in `loop`'s resume, and the remark "not elided in _Z4loopi.resume"). The caller's returning unhandled_exception is what blocks
// it: a stored exception_ptr member, a rethrowing await_resume that is not `noexcept`
// and a conditional destroy in the task's destructor each leave the elision in place.
//
// -DATTR='[[clang::coro_await_elidable]]' marks the task type: with LEAF=1 LOOP=1 the
// count is 2 again (the awaited call `co_await leaf(v)` is a safe elide context, elided
// whatever the promise does). That is what vtr::task carries (VTR_CORO_AWAIT_ELIDABLE);
// libraries/core/coro/tests/coro_elide_test.cpp counts the frames at run time. GCC 14
// ignores the attribute (a -Wattributes warning, hence the macro) and allocates a frame
// per awaited call with or without it; its count of 2 here is call sites, not calls.
#include <coroutine>
#include <exception>
#include <utility>

[[gnu::noinline]] void rethrow_kept(std::exception_ptr& slot) {
  std::rethrow_exception(std::exchange(slot, nullptr));
}
[[gnu::noinline]] void keep(std::exception_ptr& slot) noexcept { slot = std::current_exception(); }

#ifndef ATTR
#define ATTR
#endif
template <class T, bool Store>
struct ATTR task {
  struct promise_type {
    std::coroutine_handle<> cont;
    T value;
    std::exception_ptr failure;
    void unhandled_exception() noexcept {
      if constexpr (Store)
        keep(failure);
      else
        __builtin_trap();
    }
    task get_return_object() noexcept {
      return task{std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    struct final_awaiter {
      bool await_ready() noexcept { return false; }
      std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> self) noexcept {
        return self.promise().cont;
      }
      void await_resume() noexcept {}
    };
    final_awaiter final_suspend() noexcept { return {}; }
    void return_value(T x) noexcept { value = x; }
  };
  std::coroutine_handle<promise_type> frame;
  explicit task(std::coroutine_handle<promise_type> x) : frame(x) {}
  task(task&& o) noexcept : frame(std::exchange(o.frame, {})) {}
  ~task() {
    if (frame)
      frame.destroy();
  }
  struct awaiter {
    std::coroutine_handle<promise_type> frame;
    bool await_ready() noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
      frame.promise().cont = caller;
      return frame;
    }
    T await_resume() {
      if (frame.promise().failure) [[unlikely]]
        rethrow_kept(frame.promise().failure);
      return frame.promise().value;
    }
  };
  awaiter operator co_await() && noexcept { return awaiter{frame}; }
};

task<int, LEAF> leaf(int x) { co_return x + 1; }
task<int, LOOP> loop(int n) {
  int v = 0;
  for (int i = 0; i < n; ++i)
    v = co_await leaf(v);
  co_return v;
}

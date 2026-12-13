// Deep propagation, the case the thesis is about: a failure four non-inlined layers below
// its handler, each layer doing a little work on the value.
//
//   sync_top   plain functions: std::expected<uint32_t, err> and `if (!r) return
//              std::unexpected(r.error())` per layer (-DVARIANT_RC), or uint32_t and a
//              throw at the leaf (-DVARIANT_EH).
//   coro_top   the same four layers as lazy coroutines awaiting each other, the shape of
//              vtr's I/O code (fat.hpp: read -> sector -> load -> read_blocks). The task is
//              vtr::task (libraries/core/coro/include/vtr/coro/task.hpp) reduced to what
//              this needs; in the EH variant the promise keeps a std::exception_ptr and
//              await_resume rethrows it, which is what carrying an exception across
//              co_await takes.
//
// The leaf fails for x == 0xdead.
#include "callers.hpp"

#include <coroutine>
#include <cstddef>
#include <expected>
#include <new>
#include <utility>
#if defined(VARIANT_EH)
#include <exception>
#endif

namespace probe {
namespace {

enum class err : std::uint8_t { io, bad };

// --- synchronous ---------------------------------------------------------------------------

#if defined(VARIANT_RC)
using sres = std::expected<std::uint32_t, err>;
[[gnu::noinline]] sres s_leaf(std::uint32_t x) noexcept {
  if (x == 0xdead)
    return std::unexpected(err::io);
  return x * 3 + 1;
}
[[gnu::noinline]] sres s_l3(std::uint32_t x) noexcept {
  auto r = s_leaf(x);
  if (!r)
    return std::unexpected(r.error());
  return *r + 7;
}
[[gnu::noinline]] sres s_l2(std::uint32_t x) noexcept {
  auto r = s_l3(x ^ 1);
  if (!r)
    return std::unexpected(r.error());
  return *r * 5;
}
[[gnu::noinline]] sres s_l1(std::uint32_t x) noexcept {
  auto r = s_l2(x);
  if (!r)
    return std::unexpected(r.error());
  return *r - 2;
}
#else
struct io_failure {
  err e;
};
[[gnu::noinline]] std::uint32_t s_leaf(std::uint32_t x) {
  if (x == 0xdead)
    throw io_failure{err::io};
  return x * 3 + 1;
}
[[gnu::noinline]] std::uint32_t s_l3(std::uint32_t x) { return s_leaf(x) + 7; }
[[gnu::noinline]] std::uint32_t s_l2(std::uint32_t x) { return s_l3(x ^ 1) * 5; }
[[gnu::noinline]] std::uint32_t s_l1(std::uint32_t x) { return s_l2(x) - 2; }
#endif

// --- coroutines ----------------------------------------------------------------------------

// Frames come from a LIFO arena, as vtr's frame pools hand out bounded storage.
alignas(16) unsigned char arena[4096];
std::size_t arena_top = 0;

template <class T>
class task {
public:
  struct promise_type {
    std::coroutine_handle<> continuation = std::noop_coroutine();
    union {
      T value;
    };
    bool has_value = false;
#if defined(VARIANT_EH)
    std::exception_ptr ex; // the ODR hazard of the first report: present only with EH
#endif
    promise_type() noexcept {}
    ~promise_type() {
      if (has_value)
        value.~T();
    }
    static void* operator new(std::size_t n) noexcept {
      n = (n + 15) & ~std::size_t{15};
      void* p = arena + arena_top;
      arena_top += n;
      return p;
    }
    static void operator delete(void* p, std::size_t) noexcept {
      arena_top = static_cast<std::size_t>(static_cast<unsigned char*>(p) - arena);
    }
    task get_return_object() noexcept {
      return task{std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    struct final_awaiter {
      bool await_ready() noexcept { return false; }
      std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> h) noexcept {
        return h.promise().continuation;
      }
      void await_resume() noexcept {}
    };
    final_awaiter final_suspend() noexcept { return {}; }
    void return_value(T v) noexcept {
      ::new (static_cast<void*>(&value)) T(std::move(v));
      has_value = true;
    }
#if defined(VARIANT_EH)
    void unhandled_exception() noexcept { ex = std::current_exception(); }
    T take() {
      if (ex)
        std::rethrow_exception(std::move(ex));
      return std::move(value);
    }
#else
    [[noreturn]] void unhandled_exception() noexcept { __builtin_trap(); }
    T take() noexcept { return std::move(value); }
#endif
  };
  using handle = std::coroutine_handle<promise_type>;
  explicit task(handle h) noexcept : h_(h) {}
  task(task&& o) noexcept : h_(std::exchange(o.h_, {})) {}
  ~task() {
    if (h_)
      h_.destroy();
  }
  struct awaiter {
    handle h;
    bool await_ready() noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> c) noexcept {
      h.promise().continuation = c;
      return h;
    }
    T await_resume() { return h.promise().take(); }
  };
  awaiter operator co_await() && noexcept { return awaiter{h_}; }
  // Runs a task that never suspends on anything but its children (sync_wait, reduced).
  T run() {
    h_.resume();
    return h_.promise().take();
  }

private:
  handle h_;
};

#if defined(VARIANT_RC)
using cres = std::expected<std::uint32_t, err>;
task<cres> c_leaf(std::uint32_t x) {
  if (x == 0xdead)
    co_return std::unexpected(err::io);
  co_return x * 3 + 1;
}
task<cres> c_l3(std::uint32_t x) {
  auto r = co_await c_leaf(x);
  if (!r)
    co_return std::unexpected(r.error());
  co_return *r + 7;
}
task<cres> c_l2(std::uint32_t x) {
  auto r = co_await c_l3(x ^ 1);
  if (!r)
    co_return std::unexpected(r.error());
  co_return *r * 5;
}
task<cres> c_l1(std::uint32_t x) {
  auto r = co_await c_l2(x);
  if (!r)
    co_return std::unexpected(r.error());
  co_return *r - 2;
}
#else
task<std::uint32_t> c_leaf(std::uint32_t x) {
  if (x == 0xdead)
    throw io_failure{err::io};
  co_return x * 3 + 1;
}
task<std::uint32_t> c_l3(std::uint32_t x) { co_return co_await c_leaf(x) + 7; }
task<std::uint32_t> c_l2(std::uint32_t x) { co_return co_await c_l3(x ^ 1) * 5; }
task<std::uint32_t> c_l1(std::uint32_t x) { co_return co_await c_l2(x) - 2; }
#endif

} // namespace

#if defined(VARIANT_RC)
int sync_top(std::uint32_t x) {
  auto r = s_l1(x);
  if (!r) {
    note_error(static_cast<int>(r.error()));
    return -1;
  }
  return static_cast<int>(*r);
}
int coro_top(std::uint32_t x) {
  auto r = c_l1(x).run();
  if (!r) {
    note_error(static_cast<int>(r.error()));
    return -1;
  }
  return static_cast<int>(*r);
}
#else
int sync_top(std::uint32_t x) {
  try {
    return static_cast<int>(s_l1(x));
  } catch (const io_failure& f) {
    note_error(static_cast<int>(f.e));
    return -1;
  }
}
int coro_top(std::uint32_t x) {
  try {
    return static_cast<int>(c_l1(x).run());
  } catch (const io_failure& f) {
    note_error(static_cast<int>(f.e));
    return -1;
  }
}
#endif

} // namespace probe

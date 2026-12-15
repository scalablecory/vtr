// Probe: logical (async) stack traces for C++ coroutines, captured at every throw.
//
// Not vtr code: a self-contained model of `vtr::task`'s promise (lazy start, symmetric
// transfer, the exception kept in the promise and rethrown by the await) with six
// shapes of async-frame bookkeeping, selected by VARIANT:
//   0  the baseline: `vtr::task` as it is (a continuation handle in the promise).
//   1  tagged continuation: bit 0 of the stored continuation says "the awaiter is an
//      async-aware coroutine", so the continuation doubles as the parent link. No new
//      field; the chain is walked from a known frame (the promise in
//      `unhandled_exception`, or a catch that names its own frame).
//   2  1 plus a tracked current frame: a global (one per core in an image) set when an
//      async-aware coroutine resumes and cleared when it suspends, so a capture at
//      `__cxa_throw` knows which coroutine is running and walks its awaiters.
//   3  2 plus the `co_await` site: a noinline `await_suspend` records
//      `__builtin_return_address(0)` (an address in the awaiting coroutine's resume
//      function, at the await) in the awaited frame: one more word per frame.
//   4  2 without the clear at each suspend: the dispatcher (the executor's loop, a runner)
//      clears the current frame after each resume returns, so an await only sets it.
//   5  2 with the frame that was current kept per frame (`outer`, one word): a suspend
//      restores it instead of clearing, so a coroutine that resumes another inline is
//      current again when that one suspends.
// The frame of a coroutine is named by its destroy function (the frame's second word in
// both compilers' coroutine ABI); its promise starts 16 bytes in (alignment at most 16).
//
// Every throw is captured by `-Wl,--wrap=__cxa_throw`: the machine frames
// (`_Unwind_Backtrace`) and, from VARIANT 2, the async chain from the current frame, into
// a ring of records keyed by the thrown object's address. A record is found again from
// the caught object (`&e`), which a rethrow through `std::exception_ptr` keeps, so the
// trace flows through `co_await` rethrows and a `when_all`-style join untouched.
//
// Build and run (no-pie so addr2line reads the addresses as they are):
//   g++-14 -std=c++23 -O2 -g -no-pie -DVARIANT=3 -Wl,--wrap=__cxa_throw \
//     async_trace_probe.cpp -o probe && ./probe trace
//   clang++-20 (same flags; -stdlib=libstdc++ is the default)
// Modes: `trace` prints the throw's record as caught; `sizes` the frame bytes and the
// allocations of an awaited chain; `child N` and `leaf N` run N awaits of a child task or
// of a leaf awaiter for callgrind's instruction count (`valgrind --tool=callgrind`), the
// per-await cost being the difference between two N, divided by their difference.
// `run.py` builds every variant on both compilers, symbolizes and tabulates.
#include <coroutine>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <new>
#include <stdexcept>
#include <typeinfo>
#include <unwind.h>
#include <utility>

#ifndef VARIANT
#define VARIANT 3
#endif

#if defined(__clang__)
#define ELIDABLE [[clang::coro_await_elidable]]
#define ELIDABLE_ARG [[clang::coro_await_elidable_argument]]
#else
#define ELIDABLE
#define ELIDABLE_ARG
#endif

// ---- the async frame ---------------------------------------------------------------

// The first member of every async-aware promise. `continuation` is the handle resumed at
// final suspend; from VARIANT 1 its bit 0 is set when that handle's promise is itself an
// async_frame (so the walk may follow it).
struct async_frame {
  std::uintptr_t continuation = 0;
#if VARIANT == 3
  void* await_site = nullptr; // where the awaiter awaits this frame
#endif
#if VARIANT == 5
  async_frame* outer = nullptr; // the current frame when this one last resumed
#endif
};

constexpr std::size_t promise_offset = 16; // two function pointers, alignment <= 16

inline void* frame_of(const async_frame* af) {
  return const_cast<char*>(reinterpret_cast<const char*>(af)) - promise_offset;
}
inline async_frame* async_frame_at(std::uintptr_t frame) {
  return reinterpret_cast<async_frame*>(frame + promise_offset);
}
// The frame's destroy function (its second word), which names the coroutine: the resume
// word is null once GCC enters `unhandled_exception` and once Clang reaches final suspend.
inline void* resume_fn_of(const async_frame* af) {
  void* fn;
  std::memcpy(&fn, static_cast<char*>(frame_of(af)) + sizeof(void*), sizeof fn);
  return fn;
}
inline std::coroutine_handle<> continuation_of(const async_frame& af) {
  if (af.continuation == 0) // a root started by `run`: back to the executor
    return std::noop_coroutine();
  return std::coroutine_handle<>::from_address(
      reinterpret_cast<void*>(af.continuation & ~std::uintptr_t{1}));
}

#if VARIANT >= 2
// The running async-aware coroutine, or null outside one. One per core in an image.
async_frame* current_frame = nullptr;
#define SET_CURRENT(x) (current_frame = (x))
#else
#define SET_CURRENT(x) ((void)0)
#endif
// ENTER when a frame resumes, LEAVE when it suspends. VARIANT 5 restores what was current
// when the frame resumed, so a coroutine that resumes another inline (an event's waiter,
// a completion) is current again once that one suspends; 2 and 3 clear instead.
#if VARIANT == 5
#define ENTER(self) ((self)->outer = current_frame, current_frame = (self))
#define LEAVE(self) (current_frame = (self)->outer)
#else
#define ENTER(self) SET_CURRENT(self)
#define LEAVE(self) SET_CURRENT(nullptr)
#endif

// ---- the capture ring --------------------------------------------------------------

constexpr int max_frames = 16;
struct trace_record {
  const void* object = nullptr; // the thrown object
  int machine_count = 0;
  void* machine[max_frames];
  int async_count = 0;
  void* async_fn[max_frames];   // each awaiting coroutine's resume function
  void* async_site[max_frames]; // and where it awaits (VARIANT 3)
};
trace_record ring[4];
unsigned next_record = 0;

int walk_async(const async_frame* af, trace_record& out) {
  int n = 0;
  while (af && n < max_frames) {
    out.async_fn[n] = resume_fn_of(af);
#if VARIANT == 3
    out.async_site[n] = af->await_site;
#else
    out.async_site[n] = nullptr;
#endif
    ++n;
    af = (af->continuation & 1) ? async_frame_at(af->continuation & ~std::uintptr_t{1}) : nullptr;
  }
  out.async_count = n;
  return n;
}

trace_record* find(const void* object) {
  for (unsigned i = 0; i < 4; ++i) {
    trace_record& r = ring[(next_record - 1 - i) & 3];
    if (r.object == object)
      return &r;
  }
  return nullptr;
}

struct unwind_state {
  trace_record* r;
};
_Unwind_Reason_Code collect(_Unwind_Context* ctx, void* arg) {
  auto* r = static_cast<unwind_state*>(arg)->r;
  if (r->machine_count == max_frames)
    return _URC_END_OF_STACK;
  r->machine[r->machine_count++] = reinterpret_cast<void*>(_Unwind_GetIP(ctx));
  return _URC_NO_REASON;
}

// -DNO_CAPTURE, linked without --wrap: the throw's cost without any capture.
#ifndef NO_CAPTURE
extern "C" [[noreturn]] void __real___cxa_throw(void*, std::type_info*, void (*)(void*));
extern "C" [[noreturn]] void __wrap___cxa_throw(void* object, std::type_info* type,
                                                void (*destroy)(void*)) {
  trace_record& r = ring[next_record++ & 3];
  r = trace_record{};
  r.object = object;
#ifndef ASYNC_ONLY // -DASYNC_ONLY: the async walk alone, to price it apart from the unwind
  unwind_state s{&r};
  _Unwind_Backtrace(collect, &s);
#endif
#if VARIANT >= 2
  walk_async(current_frame, r);
#endif
  __real___cxa_throw(object, type, destroy);
}
#endif

// The thrown object of an exception_ptr (libstdc++ and libc++ hold only that pointer).
const void* object_of(const std::exception_ptr& p) {
  const void* o;
  std::memcpy(&o, &p, sizeof o);
  return o;
}

// ---- allocation counting -----------------------------------------------------------

std::size_t frames_allocated = 0, frame_bytes = 0;

// ---- task ----------------------------------------------------------------------------

template <class T>
class task;

struct promise_base : async_frame {
  static void* operator new(std::size_t n) {
    ++frames_allocated;
    frame_bytes += n;
    return std::malloc(n);
  }
  static void operator delete(void* p, std::size_t) { std::free(p); }

  struct initial_awaiter {
    async_frame* self;
    bool await_ready() noexcept { return false; }
    void await_suspend(std::coroutine_handle<>) noexcept {}
    void await_resume() noexcept { ENTER(self); }
  };
  initial_awaiter initial_suspend() noexcept { return {this}; }
  struct final_awaiter {
    bool await_ready() noexcept { return false; }
    template <class P>
    std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) noexcept {
#if VARIANT != 4
      LEAVE(&h.promise()); // the awaiter, if async-aware, enters itself on resume
#endif
      return continuation_of(h.promise());
    }
    void await_resume() noexcept {}
  };
  final_awaiter final_suspend() noexcept { return {}; }
  void unhandled_exception() noexcept {
    failure = std::current_exception();
#if VARIANT == 1
    // The lazy chain: the first coroutine the exception leaves adds its awaiters.
    if (trace_record* r = find(object_of(failure)); r && r->async_count == 0)
      walk_async(this, *r);
#endif
  }
  std::exception_ptr failure;

#if VARIANT >= 2
  // Every other await of an async-aware coroutine: clear on suspend, set on resume.
  template <class A>
  struct tracked {
    A inner;
    async_frame* self;
    bool await_ready() { return inner.await_ready(); }
    template <class H>
    auto await_suspend(H h) {
#if VARIANT == 4
      return inner.await_suspend(h); // the dispatcher clears; await_resume sets
#else
      LEAVE(self);
      return inner.await_suspend(h); // await_resume enters again, suspended or not
#endif
    }
    decltype(auto) await_resume() {
      ENTER(self);
      return inner.await_resume();
    }
  };
  template <class A>
    requires(!requires { typename std::remove_cvref_t<A>::is_task; })
  tracked<A> await_transform(A&& a) {
    return tracked<A>{std::forward<A>(a), this};
  }
  // A task's own awaiter sets the current frame itself; passing it through unchanged keeps
  // the call a safe elide context.
  template <class A>
    requires requires { typename std::remove_cvref_t<A>::is_task; }
  A&& await_transform(ELIDABLE_ARG A&& a) {
    return std::forward<A>(a);
  }
#endif
};

template <class T>
struct promise : promise_base {
  task<T> get_return_object() noexcept;
  void return_value(T v) noexcept { value = v; }
  T value{};
};

template <class T>
class [[nodiscard]] ELIDABLE task {
public:
  using is_task = void;
  using promise_type = promise<T>;
  using handle = std::coroutine_handle<promise_type>;
  explicit task(handle h) : h_(h) {}
  task(task&& o) noexcept : h_(std::exchange(o.h_, {})) {}
  ~task() {
    if (h_)
      h_.destroy();
  }

  struct awaiter {
    handle h;
    bool await_ready() noexcept { return false; }
    template <class P>
#if VARIANT == 3
    [[gnu::noinline]]
#endif
    std::coroutine_handle<> await_suspend(std::coroutine_handle<P> caller) noexcept {
      std::uintptr_t c = reinterpret_cast<std::uintptr_t>(caller.address());
#if VARIANT >= 1
      if constexpr (std::is_base_of_v<async_frame, P>)
        c |= 1;
#endif
      h.promise().continuation = c;
#if VARIANT == 3
      h.promise().await_site = __builtin_return_address(0);
#endif
#if VARIANT == 5
      if constexpr (std::is_base_of_v<async_frame, P>)
        LEAVE(&caller.promise()); // the child enters with the caller's outer frame
#endif
      return h;
    }
    T await_resume() {
#if VARIANT >= 2
      if (h.promise().continuation & 1)
        ENTER(async_frame_at(h.promise().continuation & ~std::uintptr_t{1}));
#endif
      if (h.promise().failure)
        std::rethrow_exception(std::exchange(h.promise().failure, nullptr));
      return h.promise().value;
    }
  };
  awaiter operator co_await() && noexcept { return awaiter{h_}; }
  handle release() { return std::exchange(h_, {}); }

private:
  handle h_;
};

template <class T>
task<T> promise<T>::get_return_object() noexcept {
  return task<T>{std::coroutine_handle<promise<T>>::from_promise(*this)};
}

// ---- a one-queue executor and a leaf await -----------------------------------------

std::coroutine_handle<> ready[64];
unsigned ready_head = 0, ready_tail = 0;
struct yield_now {
  bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { ready[ready_tail++ & 63] = h; }
  void await_resume() noexcept {}
};
[[gnu::noinline]] void run_ready() {
  while (ready_head != ready_tail) {
    ready[ready_head++ & 63].resume();
#if VARIANT == 4
    current_frame = nullptr; // nothing async-aware runs between dispatches
#endif
  }
}

// ---- the program -------------------------------------------------------------------

[[gnu::noinline]] void parse_header(int v) {
  if (v > 2)
    throw std::runtime_error("bad header");
}

task<int> read_request(int v) {
  co_await yield_now{}; // resumed from run_ready: the machine stack loses the awaiters
  parse_header(v);
  co_return v;
}
task<int> handler(int v) {
  int r = co_await read_request(v);
  co_return r + 1;
}
task<int> sibling() {
  co_await yield_now{};
  co_return 7;
}
// A join: both children run to the end, the first exception is kept and rethrown after
// (coro's when_all). The rethrow is std::rethrow_exception: the same thrown object.
task<int> join(int v) {
  std::exception_ptr first;
  int sum = 0;
  try {
    sum += co_await handler(v);
  } catch (...) {
    first = std::current_exception();
  }
  sum += co_await sibling();
  if (first)
    std::rethrow_exception(first);
  co_return sum;
}
bool quiet = false; // the `throws` mode: look the record up, print nothing

[[gnu::noinline]] void print_record(const std::exception& e) {
  trace_record* r = find(&e);
  if (quiet)
    return;
  std::printf("caught \"%s\", record %s\n", e.what(), r ? "found by &e" : "MISSING");
  if (!r)
    return;
  std::printf("machine frames (%d):", r->machine_count);
  for (int i = 0; i < r->machine_count; ++i)
    std::printf(" %p", r->machine[i]);
  std::printf("\nasync frames (%d):", r->async_count);
  for (int i = 0; i < r->async_count; ++i)
    std::printf(" %p@%p", r->async_fn[i], r->async_site[i]);
  std::printf("\n");
}

task<int> connection(int v) {
  try {
    co_return co_await join(v);
  } catch (const std::exception& e) {
    print_record(e);
    co_return -1;
  }
}

// A throw caught in the coroutine that threw: it leaves no coroutine, so only a tracked
// current frame (VARIANT 2) gives its awaiters.
task<int> local_catch(int v) {
  co_await yield_now{};
  try {
    parse_header(v);
  } catch (const std::exception& e) {
    print_record(e);
  }
  co_return 0;
}
task<int> local_connection(int v) { co_return co_await local_catch(v); }

// A coroutine resumed inline by another (an event's waiter): once it parks again, the
// resumer must be current again (VARIANT 5), not nothing (2, 3, 4).
std::coroutine_handle<> parked;
struct park {
  bool await_ready() noexcept { return false; }
  void await_suspend(std::coroutine_handle<> h) noexcept { parked = h; }
  void await_resume() noexcept {}
};
task<int> waiter() {
  co_await park{};
  co_await park{};
  co_return 0;
}
task<int> inline_resumer(int v) {
  co_await yield_now{};
  parked.resume(); // the waiter runs here, inline, and parks again
  try {
    parse_header(v);
  } catch (const std::exception& e) {
    print_record(e);
  }
  co_return 0;
}
task<int> inline_connection(int v) { co_return co_await inline_resumer(v); }

// What the return and frame addresses are inside await_suspend.
struct probe_addresses {
  bool await_ready() noexcept { return false; }
  [[gnu::noinline]] bool await_suspend(std::coroutine_handle<> h) noexcept {
    std::printf("await_suspend: return_address %p frame_address %p coroutine frame %p\n",
                __builtin_return_address(0), __builtin_frame_address(0), h.address());
    return false;
  }
  void await_resume() noexcept {}
};
task<int> show_addresses() {
  co_await probe_addresses{};
  co_return 0;
}

// The per-await cost: one child task awaited N times, and N leaf awaits.
task<int> leaf_child(int i) { co_return i; }
[[gnu::noinline]] task<int> child_loop(int n) {
  int s = 0;
  for (int i = 0; i < n; ++i)
    s += co_await leaf_child(i);
  co_return s;
}
struct ready_now {
  bool await_ready() noexcept { return false; }
  bool await_suspend(std::coroutine_handle<>) noexcept { return false; }
  int await_resume() noexcept { return 1; }
};
[[gnu::noinline]] task<int> leaf_loop(int n) {
  int s = 0;
  for (int i = 0; i < n; ++i)
    s += co_await ready_now{};
  co_return s;
}

// Not inlined: inlined into main, Clang 20 -O2 elides the root's frame onto main's stack
// and resumes it from run_ready uninitialized (seen here; not reduced further).
template <class T>
[[gnu::noinline]] T run(task<T> t) {
  auto h = t.release();
  ready[ready_tail++ & 63] = h;
  run_ready();
  T v = h.promise().value;
  h.destroy();
  return v;
}

int main(int argc, char** argv) {
  const char* mode = argc > 1 ? argv[1] : "trace";
  std::printf("variant %d, %s\n", VARIANT,
#if defined(__clang__)
              "clang"
#else
              "gcc"
#endif
  );
  if (!std::strcmp(mode, "trace")) {
    run(show_addresses());
    run(connection(5));
    run(local_connection(5));
    task<int> w = waiter();
    ready[ready_tail++ & 63] = w.release();
    run_ready(); // the waiter parks
    run(inline_connection(5));
  } else if (!std::strcmp(mode, "sizes")) {
    frames_allocated = frame_bytes = 0;
    run(connection(1));
    std::printf("connection chain without a throw: %zu frames allocated, %zu bytes\n",
                frames_allocated, frame_bytes);
    std::printf("sizeof(async_frame) %zu, promise<int> %zu\n", sizeof(async_frame),
                sizeof(promise<int>));
  } else if (!std::strcmp(mode, "child") || !std::strcmp(mode, "leaf")) {
    int n = argc > 2 ? std::atoi(argv[2]) : 1000;
    int s = mode[0] == 'c' ? run(child_loop(n)) : run(leaf_loop(n));
    std::printf("%d\n", s);
  } else if (!std::strcmp(mode, "throws")) {
    // N throws three awaits deep, each caught at `connection` and rethrown once through
    // the join's exception_ptr: the per-throw cost with and without the capture.
    int n = argc > 2 ? std::atoi(argv[2]) : 100;
    quiet = true;
    for (int i = 0; i < n; ++i)
      run(connection(5));
  }
}

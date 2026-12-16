// The capture (trace.hpp): the wraps of `__cxa_throw` and `__cxa_allocate_exception`, the
// ring of records, `find`, and the awaited part's writer (attach.hpp, for awaited.cpp).
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <typeinfo>
#include <vtr/throw_trace/detail/attach.hpp>
#include <vtr/throw_trace/trace.hpp>

// The Itanium ABI's level I backtrace (section 1.6.2 of its unwinding interface): the
// toolchain's libgcc when hosted, libraries/core/unwind's abi.hpp in an image. Declared
// here by its ABI names, so this file needs neither <unwind.h> nor the in-tree header.
//
// `__real___cxa_throw` and `__real___cxa_allocate_exception` are the runtime's own entry
// points: so named by the linker's `--wrap` in an image (libraries/core/cxxabi's abi.cpp),
// and on Linux hal/linux/throw-trace-linux's calls of libstdc++.so's (CMakeLists.txt). The
// destructor's type is the Itanium ABI's; 32-bit Arm's EHABI returns `void*` from it, a
// pointer passed through unchanged either way.
// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the ABI's names
extern "C" {
struct _Unwind_Context;
using vtr_trace_step = int (*)(_Unwind_Context*, void*);
int _Unwind_Backtrace(vtr_trace_step step, void* argument);
std::uintptr_t _Unwind_GetIP(_Unwind_Context* frame);
[[noreturn]] void __real___cxa_throw(void* object, std::type_info* type, void (*destroy)(void*));
void* __real___cxa_allocate_exception(std::size_t size) noexcept;
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

namespace vtr::throw_trace {
namespace {

// A record and its sequence: odd while a wrap writes it, even once done.
struct slot {
  std::atomic<std::uint32_t> sequence{0};
  record held;
};

// The ring and its counters. In an image they are the core's (one core runs the image's
// code; 13j's T5 makes them per core). Hosted, the interposition sends every thread's
// throws here (hal/linux/throw-trace-linux), so each thread has its own: one writer per
// ring, as the sequence protocol assumes, and a thread's records are not overwritten by
// other threads' throws. Constant-initialized, so a thread_local costs no initialization
// guard on its accesses.
// 32-bit, so no target needs libatomic; at the wrap `find` looks at fewer records (slots
// divides 2^32, so throw n still writes ring[n % slots]).
#if __STDC_HOSTED__
constinit thread_local slot ring[slots];
constinit thread_local std::atomic<std::uint32_t> thrown{0}; // this thread's throws
constinit thread_local std::atomic<std::uint32_t> torn{0};
#else
constinit slot ring[slots];
constinit std::atomic<std::uint32_t> thrown{0}; // throws so far; throw n writes ring[n % slots]
constinit std::atomic<std::uint32_t> torn{0};
#endif

// Read by `find`, so a program that calls it links the allocation wrap's other end: without
// `--wrap=__cxa_allocate_exception` this name is undefined and the link fails, instead of
// every `find` answering none (throw_trace_needs_capture).
void* (*const volatile wrapped_allocation)(std::size_t) noexcept = __real___cxa_allocate_exception;

// The _URC_ codes the walk answers (the ABI's values).
constexpr int urc_no_reason = 0;
constexpr int urc_end_of_stack = 5;

struct walk {
  record* into;
  bool skipped = false; // __wrap___cxa_throw's own frame, the first, is not kept
};

int step(_Unwind_Context* frame, void* argument) {
  walk& w = *static_cast<walk*>(argument);
  if (!w.skipped) {
    w.skipped = true;
    return urc_no_reason;
  }
  const std::uintptr_t pc = _Unwind_GetIP(frame);
  if (pc == 0)
    return urc_end_of_stack;
  if (w.into->count == max_frames) {
    w.into->truncated = true;
    return urc_end_of_stack;
  }
  w.into->frames[w.into->count++] = pc;
  return urc_no_reason;
}

} // namespace

std::optional<record> find(const std::exception& thrown_object) noexcept {
  if (wrapped_allocation == nullptr)
    return std::nullopt; // never: a volatile read, so the reference above is kept
  // The most derived object: the address `__cxa_throw` was given, whichever base the
  // catch names.
  const void* object = dynamic_cast<const void*>(&thrown_object);
  const std::uint32_t newest = thrown.load(std::memory_order_acquire);
  constexpr auto ring_size = static_cast<std::uint32_t>(slots);
  const std::uint32_t oldest = newest > ring_size ? newest - ring_size : 0;
  for (std::uint32_t n = newest; n > oldest; --n) {
    slot& s = ring[(n - 1) % slots];
    const std::uint32_t before = s.sequence.load(std::memory_order_acquire);
    if (before % 2 != 0)
      continue; // being written: a later throw took it
    const record copy = s.held;
    std::atomic_thread_fence(std::memory_order_acquire);
    if (s.sequence.load(std::memory_order_relaxed) != before) {
      torn.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    if (copy.object == object)
      return copy;
  }
  return std::nullopt;
}

namespace detail {

void attach_awaited(const void* object, void* frame, awaited_walk walk) noexcept {
  // This core's (hosted: this thread's) ring has one writer, the caller: no record changes
  // under it, and the sequence tells a concurrent `find` (an interrupt's) to retry.
  const std::uint32_t newest = thrown.load(std::memory_order_relaxed);
  const std::uint32_t kept = newest < slots ? newest : static_cast<std::uint32_t>(slots);
  for (std::uint32_t back = 1; back <= kept; ++back) {
    slot& s = ring[(newest - back) % slots];
    if (s.held.object == object) {
      if (s.held.awaited != 0)
        return; // an inner boundary already gave it its chain
      s.sequence.fetch_add(1, std::memory_order_acq_rel); // odd: being written
      bool more = false;
      s.held.awaited = walk(frame, s.held.awaiters, more);
      s.held.awaited_truncated = more;
      s.sequence.fetch_add(1, std::memory_order_release); // even: whole
      return;
    }
  }
}

} // namespace detail

stats counters() noexcept {
  return {thrown.load(std::memory_order_relaxed), torn.load(std::memory_order_relaxed)};
}

} // namespace vtr::throw_trace

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's names
// Every `__cxa_throw` of a program linked with the wrap: records the stack, then throws.
extern "C" [[noreturn, gnu::noinline]] void __wrap___cxa_throw(void* object, std::type_info* type,
                                                               void (*destroy)(void*)) {
  using namespace vtr::throw_trace;
  const std::uint32_t n = thrown.fetch_add(1, std::memory_order_acq_rel); // claims ring[n]
  slot& s = ring[n % slots];
  s.sequence.fetch_add(1, std::memory_order_acq_rel); // odd: being written
  s.held = record{object};
  walk w{&s.held};
  (void)_Unwind_Backtrace(step, &w);
  s.sequence.fetch_add(1, std::memory_order_release); // even: whole
  __real___cxa_throw(object, type, destroy);
}

// Every exception object's allocation: a record of an earlier object at the same address
// (thrown, caught and freed) is forgotten, so `find` never answers it for this one (which
// `std::make_exception_ptr` may make without a throw).
extern "C" void* __wrap___cxa_allocate_exception(std::size_t size) noexcept {
  using namespace vtr::throw_trace;
  void* object = __real___cxa_allocate_exception(size);
  for (slot& s : ring) {
    if (s.held.object != object)
      continue;
    s.sequence.fetch_add(1, std::memory_order_acq_rel);
    s.held.object = nullptr;
    s.sequence.fetch_add(1, std::memory_order_release);
  }
  return object;
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

// The capture (trace.hpp): the wraps of `__cxa_throw` and `__cxa_allocate_exception`, the
// live records, `find`, and the awaited part's writer (attach.hpp, for awaited.cpp).
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <typeinfo>
#include <vtr/throw_trace/detail/attach.hpp>
#include <vtr/throw_trace/trace.hpp>
#if !__STDC_HOSTED__
#include <vtr/core/panic.hpp>
#include <vtr/cxxabi/exception_slot.hpp>
#endif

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
#if __STDC_HOSTED__
  void (*destroy)(void*) = nullptr;
#endif
};

// Hosted entries are shared: the lock protects every non-atomic record access. No
// unwind/type/destructor callback runs under it. Image slots belong to their core;
// sequence numbers let a same-core interrupt skip an in-progress write. Constant
// initialization throughout; 32-bit counters need no libatomic on supported targets.
#if __STDC_HOSTED__
constinit slot ring[hosted_slots];
constinit std::atomic_flag table_lock{};
struct table_guard {
  table_guard() noexcept {
    while (table_lock.test_and_set(std::memory_order_acquire)) {
    }
  }
  ~table_guard() { table_lock.clear(std::memory_order_release); }
};
slot* current_slots() noexcept { return ring; }
constexpr std::size_t active_slots = hosted_slots;
constinit thread_local std::atomic<std::uint32_t> thrown{0}; // this thread's throws
constinit thread_local std::atomic<std::uint32_t> torn{0};
constinit thread_local std::atomic<std::uint32_t> dropped{0};
#else
#ifndef VTR_ALLOC_MAX_CPUS
#define VTR_ALLOC_MAX_CPUS 1
#endif
#if VTR_ALLOC_MAX_CPUS > 1
extern "C" unsigned vtr_cpu_index() noexcept;
#endif
#if defined(VTR_CXXABI_STRESS)
constexpr std::size_t image_slots = 5;
#else
constexpr std::size_t image_slots = slots;
#endif
constinit slot ring[VTR_ALLOC_MAX_CPUS][image_slots];
struct table_guard {};
slot* current_slots() noexcept {
#if VTR_ALLOC_MAX_CPUS > 1
  const unsigned core = vtr_cpu_index();
  VTR_ASSERT(core < VTR_ALLOC_MAX_CPUS);
  return ring[core];
#else
  return ring[0];
#endif
}
constexpr std::size_t active_slots = image_slots;
constinit std::atomic<std::uint32_t> thrown{0};
constinit std::atomic<std::uint32_t> torn{0};
constinit std::atomic<std::uint32_t> dropped{0};
#endif

#if __STDC_HOSTED__
void destroy_traced(void* object) {
  void (*destroy)(void*) = nullptr;
  {
    const table_guard guard;
    for (slot& s : ring) {
      if (s.held.object == object) {
        destroy = s.destroy;
        s.held.object = nullptr;
        s.destroy = nullptr;
        break;
      }
    }
  }
  if (destroy != nullptr)
    destroy(object);
}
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
  [[maybe_unused]] const table_guard guard;
  slot* entries = current_slots();
  for (std::size_t i = 0; i < active_slots; ++i) {
    slot& s = entries[i];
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
  // Walk before acquiring the hosted table lock; publish only if no earlier boundary
  // attached a chain. The caller retains the exception while this operation runs.
  record awaited;
  bool more = false;
  awaited.awaited = walk(frame, awaited.awaiters, more);
  [[maybe_unused]] const table_guard guard;
  slot* entries = current_slots();
  for (std::size_t i = 0; i < active_slots; ++i) {
    slot& s = entries[i];
    if (s.held.object == object) {
      if (s.held.awaited != 0)
        return; // an inner boundary already gave it its chain
      s.sequence.fetch_add(1, std::memory_order_acq_rel); // odd: being written
      s.held.awaited = awaited.awaited;
      for (std::size_t at = 0; at < awaited.awaited; ++at)
        s.held.awaiters[at] = awaited.awaiters[at];
      s.held.awaited_truncated = more;
      s.sequence.fetch_add(1, std::memory_order_release); // even: whole
      return;
    }
  }
}

} // namespace detail

stats counters() noexcept {
  return {thrown.load(std::memory_order_relaxed), torn.load(std::memory_order_relaxed),
          dropped.load(std::memory_order_relaxed)};
}

} // namespace vtr::throw_trace

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's names
// Every `__cxa_throw` of a program linked with the wrap: records the stack, then throws.
extern "C" [[noreturn, gnu::noinline]] void __wrap___cxa_throw(void* object, std::type_info* type,
                                                               void (*destroy)(void*)) {
  using namespace vtr::throw_trace;
  thrown.fetch_add(1, std::memory_order_relaxed);
  record captured{object};
  walk w{&captured};
  (void)_Unwind_Backtrace(step, &w);
  {
    [[maybe_unused]] const table_guard guard;
#if __STDC_HOSTED__
    slot* chosen = nullptr;
    for (slot& entry : ring) {
      if (entry.held.object == nullptr) {
        chosen = &entry;
        break;
      }
    }
    if (chosen == nullptr) {
      dropped.fetch_add(1, std::memory_order_relaxed);
    } else {
      slot& s = *chosen;
      s.destroy = destroy;
      destroy = destroy_traced;
#else
#if defined(VTR_CXXABI_STRESS)
    slot& s = current_slots()[vtr::cxxabi::slot_of_exception<5>(object).index];
#else
    slot& s = current_slots()[vtr::cxxabi::slot_of_exception(object).index];
#endif
#endif
      s.sequence.fetch_add(1, std::memory_order_acq_rel); // odd: being written
      s.held = captured;
      s.sequence.fetch_add(1, std::memory_order_release); // even: whole
#if __STDC_HOSTED__
    }
#endif
  }
  __real___cxa_throw(object, type, destroy);
}

// Every exception object's allocation: a record of an earlier object at the same address
// (thrown, caught and freed) is forgotten, so `find` never answers it for this one (which
// `std::make_exception_ptr` may make without a throw).
extern "C" void* __wrap___cxa_allocate_exception(std::size_t size) noexcept {
  using namespace vtr::throw_trace;
  void* object = __real___cxa_allocate_exception(size);
  [[maybe_unused]] const table_guard guard;
  slot* entries = current_slots();
  for (std::size_t i = 0; i < active_slots; ++i) {
    slot& s = entries[i];
    if (s.held.object != object)
      continue;
    s.sequence.fetch_add(1, std::memory_order_acq_rel);
    s.held.object = nullptr;
    s.sequence.fetch_add(1, std::memory_order_release);
  }
  return object;
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

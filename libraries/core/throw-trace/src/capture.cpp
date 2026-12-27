// The capture (trace.hpp): the wraps of `__cxa_throw` and `__cxa_allocate_exception`, the
// live records, `find`, and the awaited part's writer (attach.hpp, for awaited.cpp).
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <new>
#include <optional>
#include <typeinfo>
#include <vtr/throw_trace/attach.hpp>
#include <vtr/throw_trace/printer.hpp>
#include <vtr/throw_trace/trace.hpp>
#if !__STDC_HOSTED__
#include <vtr/core/panic.hpp>
#include <vtr/cxxabi/exception_slot.hpp>
#include <vtr/cxxabi/runtime.hpp>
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
#if !__STDC_HOSTED__
void* __real_vtr_exception_take(std::size_t bytes) noexcept;
void __real_vtr_exception_give(void* memory, std::size_t bytes) noexcept;
#endif
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

#if VTR_ASYNC_FRAMES
// The awaited frames from this core's current one into `out` (awaited.cpp): weak, so a program
// with no coroutine, which does not link that file, walks none.
extern "C" [[gnu::weak]] std::uint8_t vtr_throw_trace_walk_current(std::uintptr_t* out,
                                                                   bool& out_more) noexcept;
#endif

namespace vtr::throw_trace {
namespace {

using destructor = void (*)(void*);

// The records, one kind for a hosted process and one for an image, each with the same four
// operations: `keep` a throw's record and answer the destructor to throw with, `copy_of` an
// exception's record, `attach` its awaited part, and `forget` an earlier object at an
// address just allocated. Constant initialization throughout; 32-bit counters need no
// libatomic on supported targets.
#if __STDC_HOSTED__

// All threads share the table, and nothing waits for another thread: that thread may be the
// one a signal handler interrupted, or one that a child of fork() does not have. A place is
// taken by the exchange of `object`, and until the exception's end only the thread that
// throws it writes the record. What such a thread leaves half written stays taken, and the
// later exceptions have the other places.
enum class awaited_part : std::uint8_t { none, writing, whole };
struct slot {
  std::atomic<const void*> object{nullptr}; // null: free; `taken`: a throw is writing it
  std::atomic<awaited_part> awaited{awaited_part::none};
  record held; // its awaited part is read only once `awaited` is whole
  destructor destroy = nullptr;
};
// The places are in blocks, the first one static. When every place is taken, a thread asks the
// system for a further block and appends it; no block is ever given back, so a reader needs
// no lock. Two threads that append at once each add one.
struct block {
  std::atomic<block*> next{nullptr};
  std::size_t count = 0; // of the places, which follow
  slot* places = nullptr;
};
constinit slot first_places[hosted_slots];
constinit block table{.count = hosted_slots, .places = first_places};
constexpr char mark = 0;
constexpr const void* taken = &mark;                         // no exception's address
constinit thread_local std::atomic<std::uint32_t> thrown{0}; // this thread's throws
constinit thread_local std::atomic<std::uint32_t> dropped{0};
constinit std::atomic<std::uint32_t> dropped_by_all{0}; // the process's
constexpr std::atomic<std::uint32_t> torn{0};           // no reader meets a record being written

slot* place_of(const void* object) noexcept {
  for (block* b = &table; b != nullptr; b = b->next.load(std::memory_order_acquire))
    for (std::size_t i = 0; i < b->count; ++i)
      if (b->places[i].object.load(std::memory_order_acquire) == object)
        return &b->places[i];
  return nullptr;
}

// Takes a free place for a throw, from a new block when no other has one; null when the
// system has no memory for that.
slot* take_place() noexcept {
  const auto taken_in = [](block& b) noexcept -> slot* {
    for (std::size_t i = 0; i < b.count; ++i) {
      const void* expected = nullptr;
      if (b.places[i].object.compare_exchange_strong(expected, taken, std::memory_order_acquire,
                                                     std::memory_order_relaxed))
        return &b.places[i];
    }
    return nullptr;
  };
  block* last = &table;
  while (true) {
    if (slot* const s = taken_in(*last))
      return s;
    block* const next = last->next.load(std::memory_order_acquire);
    if (next == nullptr)
      break;
    last = next;
  }
  constexpr std::size_t head = (sizeof(block) + alignof(slot) - 1) / alignof(slot) * alignof(slot);
  auto* const memory = static_cast<std::byte*>(detail::block_memory());
  if (memory == nullptr)
    return nullptr;
  block* const added = new (memory) block;
  added->places = reinterpret_cast<slot*>(memory + head);
  added->count = (detail::block_bytes - head) / sizeof(slot);
  for (std::size_t i = 0; i < added->count; ++i)
    new (memory + head + i * sizeof(slot)) slot;
  slot* const mine = added->places;
  mine->object.store(taken, std::memory_order_relaxed);
  block* expected = nullptr;
  while (!last->next.compare_exchange_strong(expected, added, std::memory_order_acq_rel,
                                             std::memory_order_acquire)) {
    last = expected;
    expected = nullptr;
  }
  return mine;
}

// The destructor a traced exception is thrown with, called at its final release: frees the
// place first, so the original destructor may throw and be traced itself.
void destroy_traced(void* object) {
  slot* const s = place_of(object);
  if (s == nullptr)
    return; // never: the exception was thrown with this function because it has a place
  const destructor destroy = s->destroy;
  s->object.store(nullptr, std::memory_order_release);
  if (destroy != nullptr)
    destroy(object);
}

destructor keep(void* object, const record& captured, destructor destroy) noexcept {
  slot* const s = take_place();
  if (s == nullptr) {
    dropped.fetch_add(1, std::memory_order_relaxed);
    dropped_by_all.fetch_add(1, std::memory_order_relaxed);
    return destroy;
  }
  s->held = captured;
  s->destroy = destroy;
#if VTR_ASYNC_FRAMES
  // Whole already when the throw walked from the current frame.
  s->awaited.store(captured.awaited != 0 ? awaited_part::whole : awaited_part::none,
                   std::memory_order_relaxed);
#else
  s->awaited.store(awaited_part::none, std::memory_order_relaxed);
#endif
  s->object.store(object, std::memory_order_release);
  return destroy_traced;
}

std::optional<record> copy_of(const void* object) noexcept {
  const slot* const s = place_of(object);
  if (s == nullptr)
    return std::nullopt;
  // The caller holds the exception, so its record stays; only another holder's coroutine
  // may be adding the awaited part.
  record copy;
  copy.object = object;
  copy.count = s->held.count;
  copy.truncated = s->held.truncated;
  for (std::size_t i = 0; i < copy.count; ++i)
    copy.frames[i] = s->held.frames[i];
  if (s->awaited.load(std::memory_order_acquire) == awaited_part::whole) {
    copy.awaited = s->held.awaited;
    copy.awaited_truncated = s->held.awaited_truncated;
    for (std::size_t i = 0; i < copy.awaited; ++i)
      copy.awaiters[i] = s->held.awaiters[i];
  }
  return copy;
}

void attach(const void* object, const record& from) noexcept {
  slot* const s = place_of(object);
  auto none = awaited_part::none;
  if (s == nullptr || from.awaited == 0 ||
      !s->awaited.compare_exchange_strong(none, awaited_part::writing, std::memory_order_acquire,
                                          std::memory_order_relaxed))
    return; // no place, no chain, or an inner boundary already gave it its chain
  s->held.awaited = from.awaited;
  s->held.awaited_truncated = from.awaited_truncated;
  for (std::size_t i = 0; i < from.awaited; ++i)
    s->held.awaiters[i] = from.awaiters[i];
  s->awaited.store(awaited_part::whole, std::memory_order_release);
}

// Every traced exception gives its place back in destroy_traced, before its memory is freed.
void forget(const void*) noexcept {}

#else

// A record and its sequence: odd while a wrap writes it, even once done.
struct slot {
  std::atomic<std::uint32_t> sequence{0};
  record held;
};

// The slots belong to their core; sequence numbers let a same-core interrupt skip an
// in-progress write.
#ifndef VTR_ALLOC_MAX_CPUS
#define VTR_ALLOC_MAX_CPUS 1
#endif
#if VTR_ALLOC_MAX_CPUS > 1
extern "C" unsigned vtr_cpu_index() noexcept;
#endif
// The trace of an exception that lies in no slot is in the same piece of memory, after it
// (`__wrap_vtr_exception_take`), so it goes when the exception goes.
struct memory_slot {
  slot trace;
  std::atomic<memory_slot*> next{nullptr}; // the same core's, taken earlier
  const std::byte* memory = nullptr;       // the piece: the exception, then this
};
static_assert(slots == vtr::cxxabi::slots_per_core);
constinit slot ring[VTR_ALLOC_MAX_CPUS][slots];
constinit std::atomic<memory_slot*> in_memory[VTR_ALLOC_MAX_CPUS];
std::size_t this_core() noexcept {
#if VTR_ALLOC_MAX_CPUS > 1
  const unsigned core = vtr_cpu_index();
  VTR_ASSERT(core < VTR_ALLOC_MAX_CPUS);
  return core;
#else
  return 0;
#endif
}
constinit std::atomic<std::uint32_t> thrown{0};
constinit std::atomic<std::uint32_t> torn{0};
constinit std::atomic<std::uint32_t> dropped{0}; // throws whose piece had no room for a trace

// Calls `seen` with each of this core's slots until it answers true.
template <class F>
void each_slot(F seen) noexcept {
  const std::size_t core = this_core();
  for (slot& s : ring[core])
    if (seen(s))
      return;
  for (memory_slot* m = in_memory[core].load(std::memory_order_acquire); m != nullptr;
       m = m->next.load(std::memory_order_acquire))
    if (seen(m->trace))
      return;
}

void write(slot& s, const record& held) noexcept {
  s.sequence.fetch_add(1, std::memory_order_acq_rel); // odd: being written
  s.held = held;
  s.sequence.fetch_add(1, std::memory_order_release); // even: whole
}

destructor keep(void* object, const record& captured, destructor destroy) noexcept {
  const vtr::cxxabi::exception_slot at = vtr::cxxabi::slot_of_exception(object);
  if (at.index < slots) {
    write(ring[at.core][at.index], captured);
    return destroy;
  }
  // The piece that it lies in: usually the first, just taken.
  for (memory_slot* m = in_memory[at.core].load(std::memory_order_acquire); m != nullptr;
       m = m->next.load(std::memory_order_acquire))
    if (m->memory < object && object < static_cast<const void*>(m)) {
      write(m->trace, captured);
      return destroy;
    }
  dropped.fetch_add(1, std::memory_order_relaxed);
  return destroy;
}

std::optional<record> copy_of(const void* object) noexcept {
  std::optional<record> found;
  each_slot([&](slot& s) {
    const std::uint32_t before = s.sequence.load(std::memory_order_acquire);
    if (before % 2 != 0)
      return false; // being written: a later throw took it
    const record copy = s.held;
    std::atomic_thread_fence(std::memory_order_acquire);
    if (s.sequence.load(std::memory_order_relaxed) != before) {
      torn.fetch_add(1, std::memory_order_relaxed);
      return false;
    }
    if (copy.object == object)
      found = copy;
    return found.has_value();
  });
  return found;
}

void attach(const void* object, const record& from) noexcept {
  each_slot([&](slot& s) {
    if (s.held.object != object)
      return false;
    if (s.held.awaited != 0)
      return true; // an inner boundary already gave it its chain
    s.sequence.fetch_add(1, std::memory_order_acq_rel); // odd: being written
    s.held.awaited = from.awaited;
    for (std::size_t at = 0; at < from.awaited; ++at)
      s.held.awaiters[at] = from.awaiters[at];
    s.held.awaited_truncated = from.awaited_truncated;
    s.sequence.fetch_add(1, std::memory_order_release); // even: whole
    return true;
  });
}

void forget(const void* object) noexcept {
  each_slot([&](slot& s) {
    if (s.held.object == object) {
      s.sequence.fetch_add(1, std::memory_order_acq_rel);
      s.held.object = nullptr;
      s.sequence.fetch_add(1, std::memory_order_release);
    }
    return false;
  });
}

// Where the trace starts in the piece for an exception of `bytes`.
constexpr std::size_t trace_offset(std::size_t bytes) noexcept {
  return (bytes + alignof(memory_slot) - 1) / alignof(memory_slot) * alignof(memory_slot);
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
#if defined(__arm__)
  if (pc == 0xfffffffe) // what a reset leaves in lr, without its Thumb bit: nobody's address
    return urc_end_of_stack;
#endif
  if (w.into->count == max_frames) {
    w.into->truncated = true;
    return urc_end_of_stack;
  }
  w.into->frames[w.into->count++] = pc;
  return urc_no_reason;
}

} // namespace

std::optional<record> find(const std::exception& thrown_object) noexcept {
  // The most derived object: the address `__cxa_throw` was given, whichever base the
  // catch names.
  return detail::find_at(dynamic_cast<const void*>(&thrown_object));
}
std::optional<record> find(const std::exception_ptr& thrown_object) noexcept {
  const void* const object = detail::object_of(thrown_object);
  return object != nullptr ? detail::find_at(object) : std::nullopt;
}

namespace detail {

std::optional<record> find_at(const void* object) noexcept {
  if (wrapped_allocation == nullptr)
    return std::nullopt; // never: a volatile read, so the reference above is kept
  return copy_of(object);
}

std::uint32_t dropped_in_all() noexcept {
#if __STDC_HOSTED__
  return dropped_by_all.load(std::memory_order_relaxed);
#else
  return dropped.load(std::memory_order_relaxed);
#endif
}

void attach_awaited(const void* object, void* frame, awaited_walk walk) noexcept {
  // Walk before a record is touched. The caller retains the exception while this runs.
  record awaited;
  bool more = false;
  awaited.awaited = walk(frame, awaited.awaiters, more);
  awaited.awaited_truncated = more;
  attach(object, awaited);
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
#if VTR_ASYNC_FRAMES
  // The tasks waiting for the coroutine that throws (decision 0107 item 4), from awaited.cpp,
  // which a program with coroutines links: its boundaries then find the chain there.
  if (vtr_throw_trace_walk_current != nullptr) {
    bool more = false;
    captured.awaited = vtr_throw_trace_walk_current(captured.awaiters, more);
    captured.awaited_truncated = more;
  }
#endif
  __real___cxa_throw(object, type, keep(object, captured, destroy));
}

// Every exception object's allocation: a record of an earlier object at the same address
// (thrown, caught and freed) is forgotten, so `find` never answers it for this one (which
// `std::make_exception_ptr` may make without a throw).
extern "C" void* __wrap___cxa_allocate_exception(std::size_t size) noexcept {
  void* object = __real___cxa_allocate_exception(size);
  vtr::throw_trace::forget(object);
  return object;
}

#if !__STDC_HOSTED__
// The memory of an exception that lies in no slot (vtr/cxxabi/runtime.hpp), with room for its
// trace. When that is more than there is, the exception has its memory without one.
extern "C" void* __wrap_vtr_exception_take(std::size_t bytes) noexcept {
  using namespace vtr::throw_trace;
  constexpr std::size_t most = SIZE_MAX - alignof(memory_slot) - sizeof(memory_slot);
  const std::size_t offset = bytes <= most ? trace_offset(bytes) : 0;
  auto* const memory = static_cast<std::byte*>(
      bytes <= most ? __real_vtr_exception_take(offset + sizeof(memory_slot)) : nullptr);
  if (memory == nullptr)
    return __real_vtr_exception_take(bytes);
  auto* const mine = new (memory + offset) memory_slot;
  mine->memory = memory;
  std::atomic<memory_slot*>& first = in_memory[this_core()];
  mine->next.store(first.load(std::memory_order_relaxed), std::memory_order_relaxed);
  first.store(mine, std::memory_order_release);
  return memory;
}
extern "C" void __wrap_vtr_exception_give(void* memory, std::size_t bytes) noexcept {
  using namespace vtr::throw_trace;
  std::atomic<memory_slot*>* link = &in_memory[this_core()];
  while (memory_slot* const m = link->load(std::memory_order_relaxed)) {
    if (m->memory == memory) {
      link->store(m->next.load(std::memory_order_relaxed), std::memory_order_release);
      __real_vtr_exception_give(memory, trace_offset(bytes) + sizeof(memory_slot));
      return;
    }
    link = &m->next;
  }
  __real_vtr_exception_give(memory, bytes);
}
#endif
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

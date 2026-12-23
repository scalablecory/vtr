// The capture on Windows (windows.hpp): the replaced runtime functions, the table of records,
// `find`, `counters` and the awaited part's writer.
#ifdef _DLL
#error "throw-trace's capture needs the static C++ runtime: a DLL's own calls cannot be replaced"
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <intrin.h>
#include <iterator>
#include <optional>
#include <vtr/throw_trace/attach.hpp>
#include <vtr/throw_trace/microsoft_abi.hpp>
#include <vtr/throw_trace/trace.hpp>
#include <vtr/throw_trace/windows.hpp>

// `__real_NAME` is the runtime's NAME, and `__wrap_NAME` takes its calls (CMakeLists.txt has
// the same names). The exception_ptr functions have C++ linkage, so their names are mangled.
// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's names
extern "C" {
[[noreturn]] void __real__CxxThrowException(void* object, void* info);
void __real___DestructExceptionObject(void* record, int abnormal);
void __real_RaiseException(DWORD code, DWORD flags, DWORD count, const ULONG_PTR* parameters);
void real_current(void* out) noexcept __asm__("__real_?__ExceptionPtrCurrentException@@YAXPEAX@Z");
[[noreturn]] void
real_rethrow(const void* held) __asm__("__real_?__ExceptionPtrRethrow@@YAXPEBX@Z");
void real_destroy(void* held) noexcept __asm__("__real_?__ExceptionPtrDestroy@@YAXPEAX@Z");
void real_assign(void* to, const void* from) noexcept
    __asm__("__real_?__ExceptionPtrAssign@@YAXPEAXPEBX@Z");

[[noreturn]] void __wrap__CxxThrowException(void* object, void* info);
void __wrap___DestructExceptionObject(void* record, int abnormal);
void __wrap_RaiseException(DWORD code, DWORD flags, DWORD count, const ULONG_PTR* parameters);
void wrap_current(void* out) noexcept __asm__("__wrap_?__ExceptionPtrCurrentException@@YAXPEAX@Z");
[[noreturn]] void
wrap_rethrow(const void* held) __asm__("__wrap_?__ExceptionPtrRethrow@@YAXPEBX@Z");
void wrap_destroy(void* held) noexcept __asm__("__wrap_?__ExceptionPtrDestroy@@YAXPEAX@Z");
void wrap_assign(void* to, const void* from) noexcept
    __asm__("__wrap_?__ExceptionPtrAssign@@YAXPEAXPEBX@Z");

// The runtime's pointer to the record of the exception this thread handles.
void** __current_exception();
// What runs a handler, for each of the two forms of tables that a compiler writes. Only
// their addresses are used.
void call_handler_3() __asm__(
    "?CxxCallCatchBlock@__FrameHandler3@@SAPEAXPEAU_EXCEPTION_RECORD@@@Z");
void call_handler_4() __asm__(
    "?CxxCallCatchBlock@__FrameHandler4@@SAPEAXPEAU_EXCEPTION_RECORD@@@Z");
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)
// /wrap takes a library's function as it is, loaded or not, and a program that holds no
// exception_ptr loads none of these: one of them brings the file that has them all.
#pragma comment(linker, "/INCLUDE:?__ExceptionPtrRethrow@@YAXPEBX@Z")
// The runtime calls RaiseException through its import's address. LLD 20 points that address at
// the wrap but does not count it as a use, and would drop the wrap as unused.
#pragma comment(linker, "/INCLUDE:__wrap_RaiseException")

namespace vtr::throw_trace {
namespace {

// The records; one whose `object` is null is free. Every access holds the lock, and nothing
// is called under it but what is in this namespace.
constinit record table[hosted_slots];
constinit SRWLOCK table_lock = SRWLOCK_INIT;
struct table_guard {
  table_guard() noexcept { AcquireSRWLockExclusive(&table_lock); }
  table_guard(const table_guard&) = delete;
  table_guard& operator=(const table_guard&) = delete;
  ~table_guard() { ReleaseSRWLockExclusive(&table_lock); }
};

constinit thread_local std::uint32_t thrown = 0; // this thread's
constinit thread_local std::uint32_t dropped = 0;

// Under the lock.
record* record_at(const void* object) noexcept {
  for (record& r : table)
    if (r.object == object)
      return &r;
  return nullptr;
}

// Frees the records of objects in [low, high). Under the lock.
void forget_between(std::uintptr_t low, std::uintptr_t high) noexcept {
  for (record& r : table) {
    const auto object = reinterpret_cast<std::uintptr_t>(r.object);
    if (object >= low && object < high)
      r.object = nullptr;
  }
}

// Before `object` is raised by a function whose stack begins at `here`: frees the records of
// what this thread left on its stack below, where nothing lives, and one of an earlier object
// at the new one's address, also where the new record will find no room. The bounds are those
// of the stack in use, so a fiber gives up nothing of another's.
void forget_stale(const void* here, const void* object) noexcept {
  ULONG_PTR low = 0, high = 0;
  GetCurrentThreadStackLimits(&low, &high);
  const table_guard guard;
  forget_between(low, reinterpret_cast<std::uintptr_t>(here));
  if (record* const stale = record_at(object))
    stale->object = nullptr;
}

// Keeps `held` for held.object, in place of what an earlier object there had.
void keep(const record& held) noexcept {
  const table_guard guard;
  record* at = record_at(held.object);
  if (at == nullptr)
    at = record_at(nullptr);
  if (at == nullptr)
    ++dropped;
  else
    *at = held;
}

void forget(const void* object) noexcept {
  if (object == nullptr)
    return;
  const table_guard guard;
  if (record* const r = record_at(object))
    r->object = nullptr;
}

std::optional<record> copy_of(const void* object) noexcept {
  if (object == nullptr)
    return std::nullopt;
  const table_guard guard;
  const record* const r = record_at(object);
  return r != nullptr ? std::optional(*r) : std::nullopt;
}

// The record of the C++ exception that this thread handles, or null.
const std::byte* handled() noexcept {
  const auto* const current = static_cast<const std::byte*>(*__current_exception());
  return current != nullptr && microsoft::is_cxx(current) ? current : nullptr;
}
const void* handled_object() noexcept {
  const std::byte* const current = handled();
  return current != nullptr ? microsoft::object_of(current) : nullptr;
}

// A std::rethrow_exception that has not raised its copy yet. The copy's constructor may throw,
// catch and rethrow exceptions of its own meanwhile, so what is raised is this one only when
// the throw's description is the same, no throw has just announced it, and it is not the
// exception being handled, which a `throw;` raises again.
struct rethrow {
  const std::byte* info;       // the description of the original throw
  std::optional<record> trace; // the held copy's record, if it has one
  rethrow* outer;
};
constinit thread_local rethrow* rethrowing = nullptr;
// The object a throw on this thread is about to raise.
constinit thread_local const void* announced = nullptr;

// Makes `r` the thread's innermost rethrow while it is in scope, which ends by the exception.
struct rethrow_scope {
  explicit rethrow_scope(rethrow& r) noexcept { rethrowing = &r; }
  rethrow_scope(const rethrow_scope&) = delete;
  rethrow_scope& operator=(const rethrow_scope&) = delete;
  ~rethrow_scope() { rethrowing = outer; }
  rethrow* outer = rethrowing;
};

// Gives back the reference of the exception_ptr at `held` when others have one too, and
// returns true. False when it is the last, whose exception's record is then gone, or when
// there is nothing to count: the runtime's own function is to end it. Reading the count and
// then calling that function would not do: two threads could both see two owners, and neither
// would free the record.
bool released(const void* held) noexcept {
  const std::byte* const record = microsoft::record_of(held);
  if (record == nullptr)
    return false;
  std::atomic_ref owners(
      *reinterpret_cast<std::uint32_t*>(microsoft::count_of(held) + microsoft::owners_at));
  std::uint32_t seen = owners.load(std::memory_order_acquire);
  while (seen > 1)
    if (owners.compare_exchange_weak(seen, seen - 1, std::memory_order_acq_rel))
      return true;
  forget(microsoft::object_of(record));
  return false;
}

// The addresses of one function's code, empty when the system knows none.
struct code_range {
  std::uintptr_t begin = 0, end = 0;
  explicit code_range(void (*function)()) noexcept {
    const auto at = reinterpret_cast<std::uintptr_t>(function);
    DWORD64 image = 0;
    if (const auto* const entry = RtlLookupFunctionEntry(at, &image, nullptr)) {
      begin = image + entry->BeginAddress;
      end = image + entry->EndAddress;
    }
  }
  [[nodiscard]] bool holds(void* pc) const noexcept {
    const auto at = reinterpret_cast<std::uintptr_t>(pc);
    return at > begin && at <= end;
  }
};

// The frames that a call from a handler adds to those it has on Linux. A handler here is a
// function of its own, called on top of the stack that threw: by the runtime's helper, which
// call_handler_3 or _4 calls, which a function of the system's calls. The next frame is the
// function that the handler belongs to, at its call that threw. The handler's own frame,
// which stays, is named as that function and says where in it the program is.
constexpr std::size_t frames_per_handler = 4;

// Writes the return addresses `taken` (the first `count` are set) into `out`, without those.
void keep_frames(void* const* taken, std::size_t count, record& out) noexcept {
  const code_range with_3(call_handler_3), with_4(call_handler_4);
  for (std::size_t i = 0; i < count; ++i) {
    if (i + 1 < count && (with_3.holds(taken[i + 1]) || with_4.holds(taken[i + 1]))) {
      i += frames_per_handler - 1;
      continue;
    }
    if (out.count == max_frames) {
      out.truncated = true;
      return;
    }
    out.frames[out.count++] = reinterpret_cast<std::uintptr_t>(taken[i]);
  }
}

// A thread that ends: nothing on its stack lives on.
void NTAPI on_thread(void* /*module*/, DWORD reason, void* /*reserved*/) {
  if (reason != DLL_THREAD_DETACH)
    return;
  ULONG_PTR low = 0, high = 0;
  GetCurrentThreadStackLimits(&low, &high);
  const table_guard guard;
  forget_between(low, high);
}

} // namespace

std::optional<record> find(const std::exception& thrown_object) noexcept {
  return copy_of(dynamic_cast<const void*>(&thrown_object)); // the most derived object
}

stats counters() noexcept { return {.thrown = thrown, .torn = 0, .dropped = dropped}; }

namespace detail {

void attach_awaited(const void* object, void* frame, awaited_walk walk) noexcept {
  record awaited;
  bool more = false;
  awaited.awaited = walk(frame, awaited.awaiters, more);
  const table_guard guard;
  record* const r = record_at(object);
  if (r == nullptr || r->awaited != 0)
    return; // none, or an inner boundary already gave it its chain
  r->awaited = awaited.awaited;
  r->awaited_truncated = more;
  std::memcpy(r->awaiters, awaited.awaiters, sizeof awaited.awaiters);
}

} // namespace detail

namespace windows_runtime {

std::size_t records_in_use() noexcept {
  const table_guard guard;
  std::size_t used = 0;
  for (const record& r : table)
    used += r.object != nullptr ? 1 : 0;
  return used;
}

} // namespace windows_runtime
} // namespace vtr::throw_trace

// The loader calls every function in this section when a thread ends; _tls_used makes it look.
#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma section(".CRT$XLT", long, read)
extern "C" __declspec(allocate(".CRT$XLT")) const PIMAGE_TLS_CALLBACK vtr_throw_trace_on_thread =
    vtr::throw_trace::on_thread;

using namespace vtr::throw_trace;

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's names
// Every throw. A `throw;` has no object: the exception it goes on with has its record.
[[noreturn, gnu::noinline]] void __wrap__CxxThrowException(void* object, void* info) {
  if (object != nullptr) {
    ++thrown;
    record captured{object};
    // From the caller of this function on: what is kept, one more to know of a deeper stack,
    // and what keep_frames leaves out, for as many handlers within handlers as an image's
    // exception pool allows.
    void* frames[max_frames + 1 + frames_per_handler * slots];
    const USHORT count = RtlCaptureStackBackTrace(1, std::size(frames), frames, nullptr);
    keep_frames(frames, count, captured);
    if (count == std::size(frames))
      captured.truncated = true;
    forget_stale(_AddressOfReturnAddress(), object);
    keep(captured);
    announced = object;
  }
  __real__CxxThrowException(object, info);
}

// The end of a caught exception's object. Its record goes first: the object's destructor may
// throw, and look for traces, itself.
void __wrap___DestructExceptionObject(void* record, int abnormal) {
  const auto* const bytes = static_cast<const std::byte*>(record);
  if (bytes != nullptr && microsoft::is_cxx(bytes))
    forget(microsoft::object_of(bytes));
  __real___DestructExceptionObject(record, abnormal);
}

// What a throw or a rethrow raises, and every other use of RaiseException, passed on as it is.
void __wrap_RaiseException(DWORD code, DWORD flags, DWORD count, const ULONG_PTR* parameters) {
  if (code == microsoft::cxx_exception && count == microsoft::cxx_parameters) {
    const auto* const object = reinterpret_cast<const void*>(parameters[1]);
    rethrow* const pending = rethrowing;
    if (object != nullptr && object == announced) {
      announced = nullptr;
    } else if (object != nullptr && pending != nullptr && object != handled_object() &&
               reinterpret_cast<const std::byte*>(parameters[2]) == pending->info) {
      rethrowing = pending->outer;
      forget_stale(_AddressOfReturnAddress(), object);
      if (pending->trace) {
        pending->trace->object = object;
        keep(*pending->trace);
      }
    }
  }
  __real_RaiseException(code, flags, count, parameters);
}

// std::current_exception: a copy on the heap, which is the same exception to whoever holds it.
// Not the same when the copy failed, and the pointer holds what that threw or a std::bad_alloc
// that all share.
void wrap_current(void* out) noexcept {
  real_current(out);
  const std::byte* const copy = microsoft::record_of(out);
  const std::byte* const current = handled();
  if (copy == nullptr || current == nullptr)
    return;
  const auto owners =
      microsoft::read<std::uint32_t>(microsoft::count_of(out), microsoft::owners_at);
  if (owners != 1 || microsoft::info_of(copy) != microsoft::info_of(current))
    return;
  if (auto trace = copy_of(microsoft::object_of(current))) {
    trace->object = microsoft::object_of(copy);
    keep(*trace);
  }
}

// std::rethrow_exception: throws a copy of the held one, at an address that only
// RaiseException is told.
[[noreturn]] void wrap_rethrow(const void* held) {
  rethrow pending{.info = nullptr, .trace = std::nullopt, .outer = rethrowing};
  if (const std::byte* const record = microsoft::record_of(held)) {
    pending.info = microsoft::info_of(record);
    pending.trace = copy_of(microsoft::object_of(record));
  }
  const rethrow_scope scope(pending);
  real_rethrow(held);
}

void wrap_destroy(void* held) noexcept {
  if (microsoft::count_of(held) != nullptr && !released(held))
    real_destroy(held);
}

// As the runtime's: a reference to the new exception first, since the old one may own it.
void wrap_assign(void* to, const void* from) noexcept {
  if (to == from)
    return;
  alignas(std::exception_ptr) std::byte old[sizeof(std::exception_ptr)];
  std::memcpy(old, to, sizeof old);
  std::memset(to, 0, sizeof old);
  real_assign(to, from);
  wrap_destroy(old);
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

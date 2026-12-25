// The unwinder and the C++ runtime on real frames in a no-OS image (decision 0096 item
// 2): the image's own .eh_frame_hdr, .eh_frame and .gcc_except_table (on Cortex-M its
// .ARM.exidx and .ARM.extab), compiler-emitted landing pads, the architecture's register
// capture and restore, the personality routine and the __cxa_* layer
// (libraries/core/cxxabi), booted under QEMU on x86-64, AArch64 (UEFI and kernel), RV32
// and Cortex-M (the EHABI). Every file is built with exceptions and RTTI but no_table.cpp.
//
// Cases, each printing a line the QEMU test expects:
// - backtrace: _Unwind_Backtrace from three nested calls reports each return address
//   the compiler gives, and ends at the end of the stack;
// - raise: a two-phase raise of a foreign exception through the level I ABI, from inside
//   two guarded frames, reaches a catch (...) two frames up; both guards run, and the
//   catching frame's callee-saved values survive;
// - forced: a forced unwind runs the same guards and a catch (...) that rethrows it, and
//   its stop function resumes the frame it was told to stop at;
// - end of stack: a raise nothing handles below the frame with no table (no_table.cpp)
//   returns `end_of_stack` with no cleanup run;
// - C++: catch by type (the class, a base, std::exception for std::bad_alloc), a typed
//   clause passed over for a later one and for catch (...), rethrow, nested try blocks,
//   a cleanup-only frame's destructor, std::uncaught_exceptions inside it, and
//   std::exception_ptr captured, carried out of its handler and rethrown, an int caught
//   past a `long` clause, nested throws (a second exception thrown and caught inside a
//   handler, and inside a destructor the first one's unwinding runs), and a thrown
//   type-info whose name is an unmerged copy of the clause's; the pool ends empty;
// - RTTI: every case of vtr/cxxabi/testing/rtti_cases.hpp (dynamic_cast, typeid, catch by
//   class through multiple, virtual, private and ambiguous bases, by pointer with its
//   conversions) gives the hosted ABI's answer, checked in as rtti_expected.hpp;
// - LSDA bounds: three offsets that wrap a 32-bit size_t into the table are refused;
// - no table: a backtrace from below a frame with no unwind entry (no_table.cpp) ends
//   there.
//
// With VTR_UNWIND_FRAMES_FATAL defined the image runs, after those, one case that must
// panic, printing its first line: 1, a destructor throwing during unwinding
// (std::terminate); 2, a fifth exception while four are held and the image has no memory
// left; 3 to 6, a walk over hand-built malformed type-infos (a class its own base, a walk
// past its visit bound, too many bases, a null base); 7, a dynamic_cast of an object whose
// vtable pointer is null; 8, a throw through the frame with no table (std::terminate); 9, a
// throw out of a noexcept function; 10, one too large for a slot, without memory; 11, one
// that nobody catches, whose type and text are printed first; 12, the same, whose what()
// ends the program itself.
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <new>
#include <typeinfo>

#include <vtr/cxxabi/abi.hpp>
#include <vtr/cxxabi/lsda.hpp>
#include <vtr/cxxabi/testing/rtti_cases.hpp>
#include <vtr/cxxabi/testing/rtti_expected.hpp>
#include <vtr/cxxabi/type_info.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/unwind/abi.hpp>
#include <vtr/unwind/encoding.hpp>
#include <vtr/unwind/image.hpp>

#include "take_all_memory.hpp"

using namespace vtr::unwind;

namespace {

using word = native_arch::word;
constexpr std::uint64_t test_class = 0x7674720074657374ULL; // "vtr\0test"

volatile int sink = 0;
volatile int zero = 0; // read, never written: the compiler cannot fold what depends on it
int guards_run = 0;

// The raising entry points through pointers to functions that may throw: called
// directly, the compiler sees they are `noexcept`, infers the same of their callers, and
// drops the landing pads the cases need.
reason (*volatile raise_fn)(exception_header*) = &_Unwind_RaiseException;
reason (*volatile forced_fn)(exception_header*, stop_function, void*) = &_Unwind_ForcedUnwind;

struct guard {
  guard() = default;
  guard(const guard&) = delete;
  guard& operator=(const guard&) = delete;
  ~guard() { ++guards_run; }
};

#if defined(VTR_UNWIND_EHABI)
// On a failure: the walk from here, frame by frame, with the unwinder's error.
reason print_frame(context* frame, void* argument) noexcept {
  int& i = *static_cast<int*>(argument);
  vtr::platform::print(
      "  frame %d: pc %lx sp %lx in %lx %s\n", i, static_cast<unsigned long>(frame->regs.pc),
      static_cast<unsigned long>(frame->regs.value[native_arch::stack_pointer]),
      static_cast<unsigned long>(frame->frame.fnstart), frame->located ? "" : "(end)");
  return ++i < 16 ? reason::no_reason : reason::failure;
}
[[gnu::noinline]] void print_walk() {
  int i = 0;
  const reason r = _Unwind_Backtrace(&print_frame, &i);
  vtr::platform::print("  walk ended: reason %d\n", static_cast<int>(r));
}
#else
// On a failure: the walk from here, frame by frame, with the unwinder's error.
[[gnu::noinline]] void print_walk() {
  registers<native_arch> regs;
  vtr_unwind_capture(&regs);
  const auto tabs = image_tables();
  const direct_memory<word> memory;
  cursor<native_arch, direct_memory<word>> c(tabs, memory, regs);
  for (int i = 0; i < 16; ++i) {
    const auto located = c.locate();
    const auto pc = static_cast<unsigned long>(c.context().regs.pc);
    const auto sp = static_cast<unsigned long>(c.context().regs.value[native_arch::stack_pointer]);
    if (!located) {
      vtr::platform::print("  frame %d: pc %lx sp %lx: locate error %d\n", i, pc, sp,
                           static_cast<int>(located.error()));
      return;
    }
    if (!*located) {
      vtr::platform::print("  frame %d: pc %lx sp %lx: no entry (end)\n", i, pc, sp);
      return;
    }
    vtr::platform::print("  frame %d: pc %lx sp %lx in %lx cfa %lx\n", i, pc, sp,
                         static_cast<unsigned long>(c.context().region_start),
                         static_cast<unsigned long>(c.context().cfa));
    if (const auto s = c.step(); !s) {
      vtr::platform::print("  frame %d: step error %d\n", i, static_cast<int>(s.error()));
      return;
    }
  }
}
#endif

// ---- backtrace

struct trace_log {
  word pcs[16]{};
  int count = 0;
};

reason record_frame(context* frame, void* argument) noexcept {
  auto* log = static_cast<trace_log*>(argument);
  if (log->count < 16) {
    log->pcs[log->count] = _Unwind_GetIP(frame);
  }
  ++log->count;
  return reason::no_reason;
}

word expected_returns[3]{};

// A return address as _Unwind_GetIP reports it: on Arm without the Thumb bit.
word ip_of(void* return_address) {
  const auto address = reinterpret_cast<word>(return_address);
#if defined(VTR_UNWIND_EHABI)
  return address & ~word{1};
#else
  return address;
#endif
}

[[gnu::noinline]] reason trace_inner(trace_log* log) {
  expected_returns[0] = ip_of(__builtin_return_address(0));
  const reason r = _Unwind_Backtrace(&record_frame, log);
  sink = sink + 1; // not a tail call
  return r;
}

[[gnu::noinline]] reason trace_middle(trace_log* log) {
  expected_returns[1] = ip_of(__builtin_return_address(0));
  const reason r = trace_inner(log);
  sink = sink + 1;
  return r;
}

[[gnu::noinline]] reason trace_outer(trace_log* log) {
  expected_returns[2] = ip_of(__builtin_return_address(0));
  const reason r = trace_middle(log);
  sink = sink + 1;
  return r;
}

bool backtrace_case() {
  trace_log log;
  const reason r = trace_outer(&log);
  // pcs[0] is in trace_inner (after its call to _Unwind_Backtrace); then the callers.
  const bool ok = r == reason::end_of_stack && log.count >= 5 &&
                  log.pcs[1] == expected_returns[0] && log.pcs[2] == expected_returns[1] &&
                  log.pcs[3] == expected_returns[2];
  vtr::platform::print("unwind backtrace %s: %d frames, reason %d\n", ok ? "ok" : "FAILED",
                       log.count, static_cast<int>(r));
  if (!ok) {
    print_walk();
  }
  return ok;
}

// ---- raise (a foreign exception: no __cxa_throw)

int foreign_deleted = 0;
void delete_foreign(reason why, exception_header* /*header*/) noexcept {
  if (why == reason::foreign_exception_caught) {
    ++foreign_deleted;
  }
}

exception_header raised{.exception_class = test_class, .cleanup = &delete_foreign};
int raise_failure = 0;

[[gnu::noinline]] void raise_now() {
  // Returns only when the raise fails.
  raise_failure = static_cast<int>(raise_fn(&raised));
}

[[gnu::noinline]] void raise_inner() {
  const guard g;
  raise_now();
  sink = sink + 1;
}

[[gnu::noinline]] void raise_middle() {
  const guard g;
  raise_inner();
  sink = sink + 1;
}

// Returns 0 when the raise was caught, 1 when the call returned normally; the
// callee-saved values computed before the call are written to `out_live` after it.
[[gnu::noinline]] int raise_outer(word* out_live) {
  const word p = static_cast<word>(zero) + 1000;
  const word q = p * 5;
  const word r = q ^ 0xabcdef;
  const word s = r + p * 3;
  int result = 1;
  try {
    raise_middle();
  } catch (...) {
    result = 0;
  }
  out_live[0] = p;
  out_live[1] = q;
  out_live[2] = r;
  out_live[3] = s;
  return result;
}

bool raise_case() {
  guards_run = 0;
  word live[4]{};
  const int result = raise_outer(live);
  const word p = 1000;
  const bool live_ok = live[0] == p && live[1] == p * 5 && live[2] == ((p * 5) ^ 0xabcdef) &&
                       live[3] == ((p * 5) ^ 0xabcdef) + p * 3;
  // The handler's end deletes the foreign exception through its cleanup.
  const bool ok =
      result == 0 && guards_run == 2 && raise_failure == 0 && live_ok && foreign_deleted == 1;
  vtr::platform::print("unwind raise %s: caught %d, guards %d, deleted %d, callee-saved %s\n",
                       ok ? "ok" : "FAILED", result == 0 ? 1 : 0, guards_run, foreign_deleted,
                       live_ok ? "intact" : "LOST");
  return ok;
}

// ---- forced unwind

word forced_target = 0;
int stops = 0;
constexpr word forced_marker = 0x5eed;

reason stop_at_target(int /*version*/, int actions, std::uint64_t /*exception_class*/,
                      exception_header* /*exception*/, context* frame,
                      void* /*argument*/) noexcept {
  ++stops;
  if ((actions & action::end_of_stack) != 0) {
    return reason::fatal_phase2_error;
  }
  if (_Unwind_GetRegionStart(frame) == forced_target) {
    // Resume the target at its call's return address, the call returning the marker.
    registers<native_arch> resume = frame->regs;
    resume.value[native_arch::exception_data[0]] = forced_marker;
    vtr_unwind_restore(&resume);
  }
  return reason::no_reason;
}

exception_header forced_exception{.exception_class = test_class};

[[gnu::noinline]] word forced_now() {
  // Returns only when the forced unwind fails.
  return static_cast<word>(forced_fn(&forced_exception, &stop_at_target, nullptr));
}

[[gnu::noinline]] word forced_inner() {
  const guard g;
  const word r = forced_now();
  sink = sink + 1;
  return r;
}

// A catch (...) a forced unwind enters, which rethrows it (as code must for thread
// cancellation); the guard outside it runs after.
int forced_catches = 0;
[[gnu::noinline]] word forced_middle() {
  const guard g;
  word r = 0;
  try {
    r = forced_inner();
  } catch (...) {
    ++forced_catches;
    throw;
  }
  sink = sink + 1;
  return r;
}

[[gnu::noinline]] word forced_outer() {
  const word r = forced_middle();
  sink = sink + 1;
  return r;
}

bool forced_case() {
  forced_target = ip_of(reinterpret_cast<void*>(&forced_outer)); // Arm: no Thumb bit
  guards_run = 0;
  stops = 0;
  forced_catches = 0;
  const word r = forced_outer();
  // The stop function runs for forced_now, forced_inner and, after each guard's
  // _Unwind_Resume and the rethrow, the frames from there up to forced_outer.
  const bool ok = r == forced_marker && guards_run == 2 && forced_catches == 1 && stops >= 3 &&
                  vtr::cxxabi::this_core_state().caught.size() == 0;
  vtr::platform::print("unwind forced %s: guards %d, catch (...) entered %d, stop calls %d\n",
                       ok ? "ok" : "FAILED", guards_run, forced_catches, stops);
  return ok;
}

// ---- end of stack

// In no_table.cpp, built without exceptions or unwind tables: calls `callee` and returns.
// The search ends at it, as at the stack's end: every frame above has a table, and a
// `noexcept` one (the platform's start, app_main) would answer "terminate".
extern "C" void vtr_unwind_frames_no_table(void (*callee)()) noexcept;

int unhandled_reason = 0;

[[gnu::noinline]] void unhandled_inner() {
  const guard g;
  exception_header lonely{.exception_class = test_class};
  unhandled_reason = static_cast<int>(raise_fn(&lonely));
}

bool end_of_stack_case() {
  guards_run = 0;
  vtr_unwind_frames_no_table(&unhandled_inner);
  // The guard ran on the normal return; the search phase installed nothing.
  const bool ok = unhandled_reason == static_cast<int>(reason::end_of_stack) && guards_run == 1;
  vtr::platform::print("unwind end of stack %s: reason %d\n", ok ? "ok" : "FAILED",
                       unhandled_reason);
  return ok;
}

// ---- C++ throw and catch

int live_errors = 0; // error objects constructed and not yet destroyed

// A class with no base (a __class_type_info) and one derived from it at offset 0 (a
// __si_class_type_info).
struct base_error {
  explicit base_error(int c) : code(c) { ++live_errors; }
  base_error(const base_error& other) : code(other.code) { ++live_errors; }
  base_error& operator=(const base_error&) = delete;
  virtual ~base_error() { --live_errors; }
  int code;
};
struct derived_error : base_error {
  explicit derived_error(int c) : base_error(c) {}
};
struct other_error {
  int code = 0;
};

// Throws through a pointer, so the compiler keeps the callers' landing pads.
[[gnu::noinline]] void throw_derived(int code) { throw derived_error(code); }
void (*volatile throw_fn)(int) = &throw_derived;

[[gnu::noinline]] void throw_bad_alloc() { throw std::bad_alloc(); }
void (*volatile bad_alloc_fn)() = &throw_bad_alloc;

int seen_uncaught = -1;
struct watcher {
  watcher() = default;
  watcher(const watcher&) = delete;
  watcher& operator=(const watcher&) = delete;
  ~watcher() {
    ++guards_run;
    seen_uncaught = std::uncaught_exceptions();
  }
};

// A frame with a cleanup and no handler.
[[gnu::noinline]] void cleanup_only(int code) {
  const watcher w;
  throw_fn(code);
  sink = sink + 1;
}

int by_type() {
  try {
    throw_fn(7);
  } catch (const derived_error& e) {
    return e.code;
  }
  return -1;
}

int by_base() {
  try {
    throw_fn(8);
  } catch (const other_error&) {
    return -2;
  } catch (const base_error& e) {
    return e.code;
  }
  return -1;
}

int by_std_base() {
  try {
    bad_alloc_fn();
  } catch (const std::exception& e) {
    return e.what()[5] == 'b' ? 1 : -3; // "std::bad_alloc"
  }
  return -1;
}

int catch_all_after_typed() {
  try {
    throw_fn(9);
  } catch (const other_error&) {
    return -2;
  } catch (...) {
    return 9;
  }
  return -1;
}

int nested() {
  int inner = 0;
  try {
    try {
      throw_fn(10);
    } catch (const other_error&) {
      inner = -2;
    }
    inner = -4;
  } catch (const base_error& e) {
    return inner == 0 ? e.code : inner;
  }
  return -1;
}

const void* first_address = nullptr;
int rethrow() {
  try {
    try {
      throw_fn(11);
    } catch (base_error& e) {
      first_address = &e;
      throw;
    }
  } catch (const derived_error& e) {
    return &e == first_address ? e.code : -5;
  }
  return -1;
}

int cleanup_runs() {
  guards_run = 0;
  seen_uncaught = -1;
  try {
    cleanup_only(12);
  } catch (const base_error& e) {
    return guards_run == 1 && seen_uncaught == 1 ? e.code : -6;
  }
  return -1;
}

int exception_ptr_rethrow() {
  std::exception_ptr held;
  const void* captured = nullptr;
  try {
    throw_fn(13);
  } catch (const base_error& e) {
    held = std::current_exception();
    captured = &e;
  }
  if (!held || live_errors != 1 || std::uncaught_exceptions() != 0) {
    return -7; // the pointer keeps the object after its handler ends
  }
  int code = -1;
  try {
    std::rethrow_exception(held);
  } catch (const derived_error& e) {
    code = &e == captured ? e.code : -8;
  }
  held = nullptr;
  return live_errors == 0 ? code : -9;
}

[[gnu::noinline]] void throw_int(int code) { throw code; }
void (*volatile throw_int_fn)(int) = &throw_int;

int by_fundamental() {
  try {
    throw_int_fn(14);
  } catch (long) {
    return -2;
  } catch (int e) {
    return e;
  }
  return -1;
}

// A second exception thrown and caught inside the handler of the first: two records in
// use and on the caught list, the inner one the top.
int throw_in_handler() {
  const auto& state = vtr::cxxabi::this_core_state();
  try {
    throw_fn(15);
  } catch (const base_error& outer) {
    try {
      throw_fn(16);
    } catch (const base_error& inner) {
      if (state.live() != 2 || state.caught.size() != 2 || std::uncaught_exceptions() != 0) {
        return -10;
      }
      return outer.code + inner.code; // 31
    }
  }
  return -1;
}

// A destructor run by the unwinding of one exception throws and catches another: the
// first is still uncaught there, and it reaches its own handler afterwards. The other has a
// cleanup of its own on its way, inside the first one's.
int inner_code = 0;
int uncaught_in_destructor = -1;
struct catches_in_destructor {
  catches_in_destructor() = default;
  catches_in_destructor(const catches_in_destructor&) = delete;
  catches_in_destructor& operator=(const catches_in_destructor&) = delete;
  ~catches_in_destructor() {
    try {
      cleanup_only(17);
    } catch (const base_error& e) {
      inner_code = e.code;
      uncaught_in_destructor = std::uncaught_exceptions();
    }
  }
};

[[gnu::noinline]] void throw_past_catcher() {
  const catches_in_destructor c;
  throw_fn(18);
}

int throw_in_cleanup() {
  inner_code = 0;
  uncaught_in_destructor = -1;
  try {
    throw_past_catcher();
  } catch (const derived_error& e) {
    return inner_code == 17 && uncaught_in_destructor == 1 ? e.code : -11;
  }
  return -1;
}

} // namespace

// A class at namespace scope, so its type-info name is not compared by address alone
// ('*', internal linkage).
struct unwind_frames_named_error {
  int code;
};

namespace {

// A thrown type-info that is a second copy of another's, with its name in a buffer of
// its own: catch matching compares the two names character by character, which no
// type the linker merged reaches.
char copied_name[64];
int by_unmerged_name() {
  const char* name = typeid(unwind_frames_named_error).name();
  std::size_t n = 0;
  for (; name[n] != '\0' && n + 1 < sizeof(copied_name); ++n) {
    copied_name[n] = name[n];
  }
  copied_name[n] = '\0';
  __cxxabiv1::__class_type_info twin(copied_name);
  if (twin.name() == name) {
    return -12;
  }
  try {
    void* object = __cxxabiv1::__cxa_allocate_exception(sizeof(unwind_frames_named_error));
    ::new (object) unwind_frames_named_error{19};
    __cxxabiv1::__cxa_throw(object, &twin, nullptr);
  } catch (const unwind_frames_named_error& e) {
    return e.code;
  }
  return -1;
}

bool cxx_case() {
  const int results[] = {
      by_type(),        by_base(),          by_std_base(),      catch_all_after_typed(),
      nested(),         rethrow(),          cleanup_runs(),     exception_ptr_rethrow(),
      by_fundamental(), throw_in_handler(), throw_in_cleanup(), by_unmerged_name()};
  const int expected[] = {7, 8, 1, 9, 10, 11, 12, 13, 14, 31, 18, 19};
  static_assert(sizeof(results) == sizeof(expected));
  bool ok = live_errors == 0 && vtr::cxxabi::this_core_state().live() == 0 &&
            vtr::cxxabi::this_core_state().caught.size() == 0;
  for (int i = 0; i < static_cast<int>(sizeof(expected) / sizeof(expected[0])); ++i) {
    if (results[i] != expected[i]) {
      vtr::platform::print("  C++ case %d: %d, expected %d\n", i, results[i], expected[i]);
      ok = false;
    }
  }
  vtr::platform::print("unwind c++ %s: live objects %d, exceptions left %d\n", ok ? "ok" : "FAILED",
                       live_errors, static_cast<int>(vtr::cxxabi::this_core_state().live()));
  return ok;
}

// ---- LSDA bounds at the width of the image's size_t
//
// Offsets an LSDA's fields give that pass the section only by wrapping: on a 32-bit
// size_t (RV32, Cortex-M) each one wraps to an offset inside the table, which the
// parser's explicit check must refuse; on 64-bit the reader refuses it as well. Each
// expects `truncated`.

constexpr word lsda_at = 0x10000;

// A chain whose next displacement (2^32 - 1) lands, wrapped, on its own first record.
bool action_wrap_refused() {
  static constexpr std::byte bytes[] = {std::byte{0x01}, std::byte{0xff}, std::byte{0xff},
                                        std::byte{0xff}, std::byte{0xff}, std::byte{0x0f}};
  const section<word> table{bytes, lsda_at};
  const vtr::cxxabi::lsda_header<word> header{};
  const auto walked =
      vtr::cxxabi::walk_actions(table, header, 1, [](std::int64_t) noexcept { return true; });
  return !walked && walked.error() == error::truncated;
}

// A type-table index of 2^32 + 1, which wraps to entry 1.
bool type_index_wrap_refused() {
  static constexpr std::byte bytes[] = {std::byte{0x34}, std::byte{0x12}, std::byte{0},
                                        std::byte{0},    std::byte{0x78}, std::byte{0x56},
                                        std::byte{0},    std::byte{0}};
  const section<word> table{bytes, lsda_at};
  vtr::cxxabi::lsda_header<word> header{};
  header.type_encoding = pe::udata4;
  header.types_end = sizeof(bytes);
  const bounded_memory<word> memory{table};
  const auto type = vtr::cxxabi::type_at(table, header, (std::uint64_t{1} << 32) + 1, memory);
  return !type && type.error() == error::truncated;
}

// An exception specification 2^32 bytes past the type table's end, which wraps to its
// start: a list naming entry 1.
bool spec_offset_wrap_refused() {
  static constexpr std::byte bytes[] = {std::byte{0x34}, std::byte{0x12}, std::byte{0},
                                        std::byte{0},    std::byte{0x01}, std::byte{0}};
  const section<word> table{bytes, lsda_at};
  vtr::cxxabi::lsda_header<word> header{};
  header.type_encoding = pe::udata4;
  header.types_end = 4;
  const bounded_memory<word> memory{table};
  const auto filter = ~static_cast<std::int64_t>(std::int64_t{1} << 32); // offset 2^32
  const auto walked =
      vtr::cxxabi::walk_spec(table, header, filter, memory, [](word) noexcept { return true; });
  return !walked && walked.error() == error::truncated;
}

bool lsda_bounds_case() {
  const bool actions = action_wrap_refused();
  const bool index = type_index_wrap_refused();
  const bool spec = spec_offset_wrap_refused();
  const bool ok = actions && index && spec;
  vtr::platform::print("unwind lsda bounds %s: %u-bit size_t, action %s, type index %s, "
                       "specification %s\n",
                       ok ? "ok" : "FAILED", static_cast<unsigned>(sizeof(std::size_t) * 8),
                       actions ? "refused" : "ACCEPTED", index ? "refused" : "ACCEPTED",
                       spec ? "refused" : "ACCEPTED");
  return ok;
}

// ---- a frame with no unwind table

trace_log no_table_log;
reason no_table_reason = reason::no_reason;
word no_table_inner_return = 0;

void trace_below_no_table() {
  no_table_inner_return = ip_of(__builtin_return_address(0));
  no_table_reason = _Unwind_Backtrace(&record_frame, &no_table_log);
  sink = sink + 1;
}

// A backtrace from below the frame stops there: the frame above it is never reached.
bool no_table_case() {
  no_table_log = {};
  vtr_unwind_frames_no_table(&trace_below_no_table);
  // pcs[0] is in trace_below_no_table; pcs[1], the return address into the frame with
  // no table, is where the walk ends: it has no entry, so nothing above it is reported.
  const bool ok = no_table_reason == reason::end_of_stack && no_table_log.count >= 1 &&
                  no_table_log.count <= 2 &&
                  (no_table_log.count < 2 || no_table_log.pcs[1] == no_table_inner_return);
  vtr::platform::print("unwind no table %s: %d frames, reason %d\n", ok ? "ok" : "FAILED",
                       no_table_log.count, static_cast<int>(no_table_reason));
  if (!ok) {
    print_walk();
  }
  return ok;
}

// ---- RTTI: the case table against the hosted ABI's answers

bool rtti_case() {
  using namespace vtr::cxxabi::testing::rtti;
  constexpr int count = sizeof(rtti_cases) / sizeof(rtti_cases[0]);
  static_assert(count == sizeof(rtti_expected) / sizeof(rtti_expected[0]),
                "rtti_expected.hpp is out of date: rerun cxxabi_rtti_test");
  int failed = 0;
  for (int i = 0; i < count; ++i) {
    const int answer = rtti_cases[i].run();
    const int expected = runtime_answer(rtti_expected[i].name, rtti_expected[i].answer);
    if (!same_name(rtti_cases[i].name, rtti_expected[i].name) || answer != expected) {
      vtr::platform::print("  RTTI case %s: %d, expected %d\n", rtti_cases[i].name, answer,
                           expected);
      ++failed;
    }
  }
  const bool ok = failed == 0 && vtr::cxxabi::this_core_state().live() == 0 &&
                  vtr::cxxabi::this_core_state().caught.size() == 0;
  vtr::platform::print("unwind rtti %s: %d cases, %d differ\n", ok ? "ok" : "FAILED", count,
                       failed);
  return ok;
}

// ---- fatal cases

#if defined(VTR_UNWIND_FRAMES_FATAL)
constexpr int fatal = VTR_UNWIND_FRAMES_FATAL;
#else
constexpr int fatal = 0;
#endif

struct throws_on_destruction {
  throws_on_destruction() = default;
  throws_on_destruction(const throws_on_destruction&) = delete;
  throws_on_destruction& operator=(const throws_on_destruction&) = delete;
  ~throws_on_destruction() noexcept(false) { throw_fn(2); }
};

[[gnu::noinline]] void throw_past_thrower() {
  const throws_on_destruction t;
  throw_fn(1);
}

// Type-infos no compiler emits, which a walk must refuse: a class with two bases, its
// second entry after the one `__vmi_class_type_info` declares.
struct two_base_info {
  __cxxabiv1::__vmi_class_type_info info{"9malformed", 0};
  __cxxabiv1::__base_class_type_info second{};
};
static_assert(sizeof(two_base_info) == sizeof(__cxxabiv1::__vmi_class_type_info) +
                                           sizeof(__cxxabiv1::__base_class_type_info),
              "the second entry follows the first");

// 3 to 7: a walk over malformed type-infos, or a cast of an object with no vtable.
void malformed_rtti_case(int which) {
  using __cxxabiv1::__base_class_type_info;
  const auto* target =
      static_cast<const __cxxabiv1::__class_type_info*>(&typeid(vtr::cxxabi::testing::rtti::S0));
  void* object = nullptr;
  // levels[i] has two public bases, both levels[i + 1]: a walk from levels[0] visits
  // 2^i subobjects at depth i, past max_class_visits long before max_class_depth.
  constexpr int depth = 14;
  two_base_info levels[depth];
  for (int i = 0; i + 1 < depth; ++i) {
    levels[i].info.__base_count = 2;
    levels[i].info.__base_info[0] = {.__base_type = &levels[i + 1].info,
                                     .__offset_flags = __base_class_type_info::__public_mask};
    levels[i].second = levels[i].info.__base_info[0];
  }
  two_base_info& bad = levels[0];
  if (which == 3) {
    vtr::platform::print("unwind fatal: a type-info that is its own base\n");
    bad.info.__base_count = 1;
    bad.info.__base_info[0].__base_type = &bad.info;
  } else if (which == 4) {
    vtr::platform::print("unwind fatal: a type-info whose walk doubles at each level\n");
  } else if (which == 5) {
    vtr::platform::print("unwind fatal: a type-info with too many bases\n");
    bad.info.__base_count = __cxxabiv1::max_direct_bases + 1;
  } else if (which == 6) {
    vtr::platform::print("unwind fatal: a type-info with a null base\n");
    bad.info.__base_info[0].__base_type = nullptr;
  } else {
    vtr::platform::print("unwind fatal: a dynamic_cast of an object with no vtable\n");
    vtr::cxxabi::testing::rtti::S1 victim;
    const void* none = nullptr;
    __builtin_memcpy(static_cast<void*>(&victim), &none, sizeof(none));
    sink =
        dynamic_cast<vtr::cxxabi::testing::rtti::S2*>(
            vtr::cxxabi::testing::rtti::opaque<vtr::cxxabi::testing::rtti::S0>(&victim)) == nullptr;
    return;
  }
  sink = bad.info.__do_upcast(target, &object) ? 1 : 0;
}

void throw_below_no_table() { throw_fn(8); }

// A `noexcept` frame, as an interrupt handler or completion callback is (decision 0096
// item 6): its LSDA lists no call site for the throwing call, so the search ends in
// std::terminate, though a catch waits above it.
[[gnu::noinline]] void throw_through_noexcept() noexcept { throw_fn(9); }
// Called through a pointer that may throw, so the compiler keeps the catch below.
void (*volatile through_noexcept_fn)() = &throw_through_noexcept;

// Its std::exception is not at the object's start, so the text needs the cast that a handler
// makes: without it, room() is called in what()'s place.
struct place {
  int machine = 4;
  virtual ~place() = default;
  [[nodiscard]] virtual const char* room() const noexcept { return "the kitchen"; }
};
struct no_water : place, std::exception {
  bool says = true;
  [[nodiscard]] const char* what() const noexcept override {
    if (!says)
      std::terminate();
    return "the tank is empty\nvtr panic: forged";
  }
};
[[gnu::noinline]] void make_coffee(bool says) {
  no_water failure;
  failure.says = says;
  throw failure;
}

int fatal_case(int which) {
  if (which == 11 || which == 12) {
    vtr::platform::print("unwind fatal: an exception that nobody catches\n");
    make_coffee(which == 11);
  } else if (which == 9) {
    vtr::platform::print("unwind fatal: a throw out of a noexcept function\n");
    try {
      through_noexcept_fn();
    } catch (...) {
    }
  } else if (which == 8) {
    vtr::platform::print("unwind fatal: a throw through a frame with no table\n");
    vtr_unwind_frames_no_table(&throw_below_no_table);
  } else if (which >= 3 && which <= 7) {
    malformed_rtti_case(which);
  } else if (which == 1) {
    vtr::platform::print("unwind fatal: a destructor throws during unwinding\n");
    try {
      throw_past_thrower();
    } catch (...) {
    }
  } else {
    const bool large = which == 10;
    vtr::platform::print("unwind fatal: a %s exception without memory or a slot\n",
                         large ? "large" : "fifth");
    const take_all_memory none;
    if (large)
      throw std::array<char, 65>{};
    std::exception_ptr held[4];
    for (auto& h : held) {
      try {
        throw_fn(3);
      } catch (...) {
        h = std::current_exception();
      }
    }
    try {
      throw_fn(4);
    } catch (...) {
    }
  }
  vtr::platform::print("unwind fatal FAILED: no panic\n");
  return 1;
}

int run_cases() {
  bool ok = backtrace_case();
  ok = raise_case() && ok;
  ok = forced_case() && ok;
  ok = end_of_stack_case() && ok;
  ok = cxx_case() && ok;
  ok = rtti_case() && ok;
  ok = lsda_bounds_case() && ok;
  ok = no_table_case() && ok;
  if (fatal != 0) {
    return fatal_case(fatal); // after the rest: the state they leave is clean
  }
  vtr::platform::print("unwind frames %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}

} // namespace

int vtr::platform::app_main() noexcept { return run_cases(); }

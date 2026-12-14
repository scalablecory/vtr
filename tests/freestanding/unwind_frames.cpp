// The unwinder on real frames in a no-OS image (decision 0096 item 2; 13j's E3): the
// image's own .eh_frame_hdr and .eh_frame, compiler-emitted unwind tables and LSDAs,
// and the architecture's register capture and restore, booted under QEMU on x86-64,
// AArch64 (UEFI and kernel) and RV32.
//
// Built with -fexceptions (this file only), so the compiler emits landing pads for the
// guards' destructors and the catch(...), and names `__gxx_personality_v0`. Until 13j's
// E4 brings the real personality routine and `__cxa_*` layer, this file defines a test
// personality that reads the LSDA's call-site table of the functions it is told about,
// and the two catch calls a catch(...) needs. No `throw`: the cases raise through the
// level I ABI directly.
//
// Cases, each printing a line the QEMU test expects:
// - backtrace: _Unwind_Backtrace from three nested calls reports each return address
//   the compiler gives, and ends at the end of the stack;
// - raise: a two-phase raise from inside two guarded frames reaches a catch(...) two
//   frames up; both guards run (their landing pads resume with _Unwind_Resume), and the
//   catching frame's callee-saved values survive;
// - forced: a forced unwind runs the same guards, and its stop function resumes the
//   frame it was told to stop at;
// - end of stack: a raise nothing handles returns `end_of_stack` with no cleanup run.
#include <cstdint>

#include <vtr/platform/platform.hpp>
#include <vtr/unwind/abi.hpp>
#include <vtr/unwind/encoding.hpp>
#include <vtr/unwind/image.hpp>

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

// The functions whose LSDA the test personality reads; any other frame is passed over.
constexpr int known_count = 4;
word known[known_count]{};

bool is_known(word region_start) {
  for (const word k : known) {
    if (k == region_start) {
      return true;
    }
  }
  return false;
}

// A call-site table entry of the LSDA (Itanium C++ ABI exception tables, as GCC and
// Clang write them): the landing pad (0 for none) and the first action's filter (0 for
// a cleanup, positive for a catch clause).
struct call_site {
  word landing_pad = 0;
  std::int64_t filter = 0;
  bool found = false;
};

call_site find_call_site(word lsda, word region_start, word ip) {
  // The LSDA is read through the image's own memory; its length is not recorded, so the
  // reader is bounded by a window larger than any table here.
  constexpr std::size_t window = 4096;
  const section<word> sec{
      std::span<const std::byte>(reinterpret_cast<const std::byte*>(lsda), window), lsda};
  const direct_memory<word> memory;
  reader<word> in(sec, 0, window);
  const std::uint8_t lpstart_encoding = in.u8();
  word lpstart = region_start;
  if (lpstart_encoding != pe::omit) {
    lpstart = in.pointer(lpstart_encoding, memory);
  }
  const std::uint8_t ttype_encoding = in.u8();
  if (ttype_encoding != pe::omit) {
    (void)in.uleb();
  }
  const std::uint8_t cs_encoding = in.u8();
  const std::uint64_t cs_length = in.uleb();
  const std::size_t cs_end = in.offset() + static_cast<std::size_t>(cs_length);
  const std::size_t actions = cs_end;
  call_site out;
  while (!in.failed() && in.offset() < cs_end) {
    const word start = in.pointer(cs_encoding, memory);
    const word length = in.pointer(cs_encoding, memory);
    const word pad = in.pointer(cs_encoding, memory);
    const std::uint64_t action = in.uleb();
    if (ip >= region_start + start && ip < region_start + start + length) {
      out.found = true;
      out.landing_pad = pad == 0 ? 0 : lpstart + pad;
      if (action != 0) {
        reader<word> record(sec, actions + static_cast<std::size_t>(action - 1), window);
        out.filter = record.sleb();
      }
      return out;
    }
  }
  return out;
}

} // namespace

extern "C" {

// The test personality (see the header comment).
reason __gxx_personality_v0(int version, int actions, std::uint64_t exception_class,
                            exception_header* exception, context* frame) noexcept {
  if (version != 1 || exception_class != test_class) {
    return reason::fatal_phase1_error;
  }
  const word start = _Unwind_GetRegionStart(frame);
  if (!is_known(start)) {
    return reason::continue_unwind;
  }
  int before = 0;
  word ip = _Unwind_GetIPInfo(frame, &before);
  if (before == 0) {
    --ip;
  }
  const call_site site = find_call_site(_Unwind_GetLanguageSpecificData(frame), start, ip);
  if (!site.found || site.landing_pad == 0) {
    return reason::continue_unwind;
  }
  const bool handler = site.filter > 0;
  if ((actions & action::search_phase) != 0) {
    return handler ? reason::handler_found : reason::continue_unwind;
  }
  const bool forced = (actions & action::force_unwind) != 0;
  if (handler && (forced || (actions & action::handler_frame) == 0)) {
    return reason::continue_unwind;
  }
  _Unwind_SetGR(frame, static_cast<int>(native_arch::exception_data[0]),
                reinterpret_cast<std::uintptr_t>(exception));
  _Unwind_SetGR(frame, static_cast<int>(native_arch::exception_data[1]),
                static_cast<_Unwind_Word>(site.filter));
  _Unwind_SetIP(frame, site.landing_pad);
  return reason::install_context;
}

// What a catch(...) calls; E4's __cxa layer replaces them.
void* __cxa_begin_catch(void* exception) noexcept { return exception; }
void __cxa_end_catch() {} // GCC declares it without noexcept
}

namespace {

struct guard {
  guard() = default;
  guard(const guard&) = delete;
  guard& operator=(const guard&) = delete;
  ~guard() { ++guards_run; }
};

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

// ---- backtrace

struct trace_log {
  word pcs[16]{};
  int count = 0;
};

reason record_frame(context* frame, void* argument) {
  auto* log = static_cast<trace_log*>(argument);
  if (log->count < 16) {
    log->pcs[log->count] = _Unwind_GetIP(frame);
  }
  ++log->count;
  return reason::no_reason;
}

word expected_returns[3]{};

[[gnu::noinline]] reason trace_inner(trace_log* log) {
  expected_returns[0] = reinterpret_cast<word>(__builtin_return_address(0));
  const reason r = _Unwind_Backtrace(&record_frame, log);
  sink = sink + 1; // not a tail call
  return r;
}

[[gnu::noinline]] reason trace_middle(trace_log* log) {
  expected_returns[1] = reinterpret_cast<word>(__builtin_return_address(0));
  const reason r = trace_inner(log);
  sink = sink + 1;
  return r;
}

[[gnu::noinline]] reason trace_outer(trace_log* log) {
  expected_returns[2] = reinterpret_cast<word>(__builtin_return_address(0));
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

// ---- raise

exception_header raised{.exception_class = test_class};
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
  known[0] = reinterpret_cast<word>(&raise_inner);
  known[1] = reinterpret_cast<word>(&raise_middle);
  known[2] = reinterpret_cast<word>(&raise_outer);
  guards_run = 0;
  word live[4]{};
  const int result = raise_outer(live);
  const word p = 1000;
  const bool live_ok = live[0] == p && live[1] == p * 5 && live[2] == ((p * 5) ^ 0xabcdef) &&
                       live[3] == ((p * 5) ^ 0xabcdef) + p * 3;
  const bool ok = result == 0 && guards_run == 2 && raise_failure == 0 && live_ok;
  vtr::platform::print("unwind raise %s: caught %d, guards %d, callee-saved %s\n",
                       ok ? "ok" : "FAILED", result == 0 ? 1 : 0, guards_run,
                       live_ok ? "intact" : "LOST");
  return ok;
}

// ---- forced unwind

word forced_target = 0;
int stops = 0;
constexpr word forced_marker = 0x5eed;

reason stop_at_target(int /*version*/, int actions, std::uint64_t /*exception_class*/,
                      exception_header* /*exception*/, context* frame, void* /*argument*/) {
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

[[gnu::noinline]] word forced_middle() {
  const guard g;
  const word r = forced_inner();
  sink = sink + 1;
  return r;
}

[[gnu::noinline]] word forced_outer() {
  const word r = forced_middle();
  sink = sink + 1;
  return r;
}

bool forced_case() {
  known[0] = reinterpret_cast<word>(&forced_inner);
  known[1] = reinterpret_cast<word>(&forced_middle);
  known[2] = 0;
  forced_target = reinterpret_cast<word>(&forced_outer);
  guards_run = 0;
  stops = 0;
  const word r = forced_outer();
  // The stop function runs for forced_now, forced_inner and, after each guard's
  // _Unwind_Resume, the frames from there up to forced_outer.
  const bool ok = r == forced_marker && guards_run == 2 && stops >= 3;
  vtr::platform::print("unwind forced %s: guards %d, stop calls %d\n", ok ? "ok" : "FAILED",
                       guards_run, stops);
  return ok;
}

// ---- end of stack

int unhandled_reason = 0;

[[gnu::noinline]] void unhandled_inner() {
  const guard g;
  exception_header lonely{.exception_class = test_class};
  unhandled_reason = static_cast<int>(raise_fn(&lonely));
}

bool end_of_stack_case() {
  known[0] = reinterpret_cast<word>(&unhandled_inner);
  known[1] = 0;
  guards_run = 0;
  unhandled_inner();
  // The guard ran on the normal return; the search phase installed nothing.
  const bool ok = unhandled_reason == static_cast<int>(reason::end_of_stack) && guards_run == 1;
  vtr::platform::print("unwind end of stack %s: reason %d\n", ok ? "ok" : "FAILED",
                       unhandled_reason);
  return ok;
}

} // namespace

int vtr::platform::app_main() noexcept {
  bool ok = backtrace_case();
  ok = raise_case() && ok;
  ok = forced_case() && ok;
  ok = end_of_stack_case() && ok;
  vtr::platform::print("unwind frames %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}

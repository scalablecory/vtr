// The capture (trace.hpp): `vtr_failure_raised`, the ring of records, and `find`.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <typeinfo>
#include <vtr/core/failure.hpp>
#include <vtr/throw_trace/trace.hpp>

// The Itanium ABI's level I backtrace (section 1.6.2 of its unwinding interface): the
// toolchain's libgcc when hosted, libraries/core/unwind's abi.hpp in an image. Declared
// here by its ABI names, so this file needs neither <unwind.h> nor the in-tree header.
extern "C" {
struct _Unwind_Context; // NOLINT(readability-identifier-naming): the ABI's name
using vtr_trace_step = int (*)(_Unwind_Context*, void*);
int _Unwind_Backtrace(vtr_trace_step step, void* argument);
std::uintptr_t _Unwind_GetIP(_Unwind_Context* frame);
}

namespace vtr::throw_trace {
namespace {

// A record and its sequence: odd while `vtr_failure_raised` writes it, even once done.
struct slot {
  std::atomic<std::uint32_t> sequence{0};
  record held;
};

slot ring[slots];
// 32-bit, so no target needs libatomic; at the wrap `find` looks at fewer records (slots
// divides 2^32, so raise n still writes ring[n % slots]).
std::atomic<std::uint32_t> raised{0}; // raises so far; raise n writes ring[n % slots]
std::atomic<std::uint32_t> torn{0};

// The _URC_ codes the walk answers (the ABI's values).
constexpr int urc_no_reason = 0;
constexpr int urc_end_of_stack = 5;

struct walk {
  record* into;
  bool skipped = false; // vtr_failure_raised's own frame, the first, is not kept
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

bool same_raise(const record& r, const std::type_info& kind, const failure& f) noexcept {
  return r.kind != nullptr && *r.kind == kind && r.code == f.code() && r.domain == f.domain() &&
         r.detail == f.detail();
}

} // namespace

std::optional<record> find(const std::exception& thrown) noexcept {
  const auto* f = dynamic_cast<const failure*>(&thrown);
  if (f == nullptr)
    return std::nullopt;
  const std::type_info& kind = typeid(thrown);
  const std::uint32_t newest = raised.load(std::memory_order_acquire);
  constexpr auto ring_size = static_cast<std::uint32_t>(slots);
  const std::uint32_t oldest = newest > ring_size ? newest - ring_size : 0;
  for (std::uint32_t n = newest; n > oldest; --n) {
    slot& s = ring[(n - 1) % slots];
    const std::uint32_t before = s.sequence.load(std::memory_order_acquire);
    if (before % 2 != 0)
      continue; // being written: a later raise took it
    const record copy = s.held;
    std::atomic_thread_fence(std::memory_order_acquire);
    if (s.sequence.load(std::memory_order_relaxed) != before) {
      torn.fetch_add(1, std::memory_order_relaxed);
      continue;
    }
    if (same_raise(copy, kind, *f))
      return copy;
  }
  return std::nullopt;
}

stats counters() noexcept {
  return {raised.load(std::memory_order_relaxed), torn.load(std::memory_order_relaxed)};
}

} // namespace vtr::throw_trace

// Called by vtr::raise just before it throws (failure.hpp).
extern "C" [[gnu::noinline]] void vtr_failure_raised(const std::type_info& kind, vtr::errc code,
                                                     const vtr::error_domain* domain,
                                                     std::uint16_t detail) noexcept {
  using namespace vtr::throw_trace;
  const std::uint32_t n = raised.fetch_add(1, std::memory_order_acq_rel); // claims ring[n]
  slot& s = ring[n % slots];
  s.sequence.fetch_add(1, std::memory_order_acq_rel); // odd: being written
  s.held = record{&kind, code, domain, detail};
  walk w{&s.held};
  (void)_Unwind_Backtrace(step, &w);
  s.sequence.fetch_add(1, std::memory_order_release); // even: whole
}

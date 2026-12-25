// How many exceptions an image can hold, and how large they may be: as many and as large as
// its memory has room for (decision 0257 item 18), each with its trace (throw-trace's
// capture). Forty are held while others come and go; each is thrown again and has the trace
// of its first throw; one of a thousand bytes; twelve handlers inside each other. Then with
// no memory left: what is thrown lies in the slots, traces included, although forty are held,
// and memory that comes back is used again. At the end nothing is left over.
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <new>
#include <optional>
#include <vtr/cxxabi/abi.hpp>
#include <vtr/cxxabi/exception_slot.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/throw_trace/trace.hpp>

#include "take_all_memory.hpp"

namespace {
namespace trace = vtr::throw_trace;

struct image_error : std::exception {
  int number;
  explicit image_error(int n) : number(n) {}
};
struct large_error : std::exception {
  std::array<unsigned char, 1000> bytes;
  explicit large_error(unsigned char fill) { bytes.fill(fill); }
};

[[gnu::noinline]] void fresh_throw(int number) { throw image_error{number}; }
void (*volatile fresh_throw_fn)(int) = fresh_throw;
[[gnu::noinline]] void large_throw(unsigned char fill) { throw large_error{fill}; }
void (*volatile large_throw_fn)(unsigned char) = large_throw;
[[gnu::noinline]] void no_memory() { throw std::bad_alloc{}; }
void (*volatile no_memory_fn)() = no_memory;
[[gnu::noinline]] void rethrow(const std::exception_ptr& ptr) { std::rethrow_exception(ptr); }
void (*volatile rethrow_fn)(const std::exception_ptr&) = rethrow;

const vtr::cxxabi::core_state& state() noexcept { return vtr::cxxabi::this_core_state(); }

// A trace to compare with, small enough to keep many on the stack.
struct digest {
  const void* object = nullptr;
  std::size_t count = 0;
  std::uintptr_t frames = 0;
  bool operator==(const digest&) const = default;
};
digest digest_of(const trace::record& r) noexcept {
  digest d{.object = r.object, .count = r.count};
  for (std::size_t at = 0; at < r.count; ++at)
    d.frames = d.frames * 31 + r.frames[at];
  return d;
}

// What a failed check prints; its answer goes into the test's.
bool check(bool ok, const char* what) noexcept {
  if (!ok)
    vtr::platform::print("throw lifetime: %s\n", what);
  return ok;
}

struct kept {
  std::exception_ptr thrown;
  digest first;
};
constexpr std::size_t many = 40;
using many_kept = std::array<kept, many>;

// Throws number `n` and keeps it with its trace.
bool keep(kept& one, int n) {
  try {
    fresh_throw_fn(n);
  } catch (const image_error& e) {
    one.thrown = std::current_exception();
    const std::optional<trace::record> r = trace::find(e);
    if (!r || r->object != static_cast<const void*>(&e) || r->count == 0)
      return false;
    one.first = digest_of(*r);
    return e.number == n;
  }
  return false;
}

// Throws the kept one again: its own object, the trace of its first throw.
bool again(const kept& one, int n, bool in_slot) {
  const std::size_t live = state().live();
  bool ok = false;
  try {
    rethrow_fn(one.thrown);
  } catch (const image_error& e) {
    const std::optional<trace::record> r = trace::find(e);
    vtr::cxxabi::record* const dependent = state().caught.top();
    ok = e.number == n && r && digest_of(*r) == one.first && dependent->primary != nullptr &&
         vtr::cxxabi::object_of(dependent->primary) == static_cast<const void*>(&e) &&
         state().live() == live + 1;
    // A dependent answers with its primary's place.
    const auto place = vtr::cxxabi::slot_of_exception(vtr::cxxabi::object_of(dependent));
    ok = ok && in_slot == (place.index < vtr::cxxabi::slots_per_core);
  }
  return ok && state().live() == live;
}

bool hold_many(many_kept& held) {
  bool ok = true;
  for (std::size_t i = 0; i < many; ++i)
    ok = ok && keep(held[i], static_cast<int>(i));
  ok = check(ok, "one of many was not kept with its trace");
  ok = check(state().live() == many && state().pool.in_use() == 1, "not in memory") && ok;
  for (int i = 0; i < 8; ++i) {
    kept later;
    ok = check(keep(later, 100 + i), "a later one has no trace") && ok;
  }
  for (std::size_t i = 0; i < many; ++i)
    ok = check(again(held[i], static_cast<int>(i), i == 0), "one thrown again is not itself") && ok;
  return ok;
}

bool hold_large() {
  bool ok = false;
  try {
    large_throw_fn(0xa5);
  } catch (const large_error& e) {
    ok = trace::find(e).has_value();
    for (const unsigned char b : e.bytes)
      ok = ok && b == 0xa5;
  }
  return check(ok, "a large one lost its bytes or its trace");
}

int nest(int depth) {
  try {
    fresh_throw_fn(depth);
  } catch (const image_error& e) {
    const int below = depth == 0 ? 0 : nest(depth - 1);
    // The handlers inside have ended: this one's exception is the current one again.
    try {
      throw;
    } catch (const image_error& mine) {
      return &mine == &e && mine.number == depth ? below + 1 : -100;
    }
  }
  return -100;
}

bool without_memory(const many_kept& held) {
  bool ok = true;
  const std::size_t live = state().live();
  {
    const take_all_memory none;
    std::array<kept, 2> more;
    ok = check(keep(more[0], 200) && keep(more[1], 201), "no slot without memory") && ok;
    ok = check(state().pool.in_use() == 3 && state().live() == live + 2, "not in the slots") && ok;
    for (std::size_t i = 0; i < vtr::cxxabi::slots_per_core; ++i) {
      try {
        no_memory_fn();
        ok = false;
      } catch (const std::bad_alloc& e) {
        ok = check(trace::find(e).has_value(), "bad_alloc has no trace") && ok;
        ok = check(state().pool.in_use() == 4, "bad_alloc has no slot") && ok;
      }
    }
    more[1].thrown = nullptr;
    ok = check(again(held[7], 7, false), "no slot to throw one in memory again") && ok;
    ok = check(again(more[0], 200, true), "no slot to throw one in a slot again") && ok;
    ok = check(again(held[0], 0, true), "the first one's trace is another's") && ok;
  }
  ok = check(state().live() == live && state().pool.in_use() == 1, "slots not given back") && ok;
  kept later;
  ok = check(keep(later, 300) && state().pool.in_use() == 1, "memory not used again") && ok;
  return ok;
}

// Every second one first, then the rest: the order of giving back is not that of taking.
bool let_go(many_kept& held) {
  for (std::size_t from : {std::size_t{1}, std::size_t{0}})
    for (std::size_t i = from; i < many; i += 2)
      held[i].thrown = nullptr;
  bool ok = check(state().live() == 0, "some are left");
  auto made = std::make_exception_ptr(image_error{1});
  try {
    rethrow_fn(made);
  } catch (const std::exception& e) {
    ok = check(!trace::find(e).has_value(), "one never thrown has another's trace") && ok;
  }
  made = nullptr;
  return check(state().live() == 0, "some are left at the end") && ok;
}
} // namespace

int vtr::platform::app_main() noexcept {
  many_kept held;
  bool ok = hold_many(held);
  ok = hold_large() && ok;
  ok = check(nest(11) == 12, "handlers inside each other") && ok;
  ok = without_memory(held) && ok;
  ok = let_go(held) && ok;
  vtr::platform::print("throw lifetime %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}

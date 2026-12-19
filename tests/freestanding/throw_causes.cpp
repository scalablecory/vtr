// Causes in a no-OS image (decision 0107 item 8), on the in-tree runtime and throw-trace's
// capture: a raise caught and wrapped by std::throw_with_nested, that wrap caught and
// wrapped again. The catch walks the nest with throw_trace::cause_of and prints three
// traces, the outermost first, each cause under "caused by", each found by its own record;
// every line the QEMU test expects is printed only when its check holds.
//
// Checked: three levels, each of its type; each trace passes through the function that
// threw it, and each cause's is deeper than the trace of what it caused; the nest holds three pool
// slots while caught (cause_of's rethrow takes the fourth, the pool's last, for its
// duration), and the pool is empty after the handler.
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <typeinfo>

#include <vtr/core/failure.hpp>
#include <vtr/cxxabi/abi.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/throw_trace/causes.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace {

namespace trace = vtr::throw_trace;

struct load_failed : std::exception {
  const char* what() const noexcept override { return "load failed"; }
};
struct request_failed : std::exception {
  const char* what() const noexcept override { return "request failed"; }
};

// Each throw from a frame of its own, through volatile pointers so no call is inlined.
[[gnu::noinline]] void read_block() { vtr::raise<vtr::io_failure>(vtr::errc::io_failure); }
void (*volatile read_block_fn)() = read_block;
[[gnu::noinline]] void load() {
  try {
    read_block_fn();
  } catch (const vtr::io_failure&) {
    std::throw_with_nested(load_failed{});
  }
}
void (*volatile load_fn)() = load;
[[gnu::noinline]] void serve() {
  try {
    load_fn();
  } catch (const load_failed&) {
    std::throw_with_nested(request_failed{});
  }
}
void (*volatile serve_fn)() = serve;

std::size_t pool_in_use() noexcept { return vtr::cxxabi::this_core_state().pool.in_use(); }

// Whether a return address lies in the code just after `fn`'s entry (Thumb's bit 0 cleared).
bool passes(const trace::record& r, void (*fn)()) noexcept {
  const auto start = reinterpret_cast<std::uintptr_t>(fn) & ~std::uintptr_t{1};
  for (std::uint8_t i = 0; i < r.count; ++i)
    if (r.frames[i] > start && r.frames[i] <= start + 256)
      return true;
  return false;
}

// Prints one level: its what(), then its frames, under `label`. Its frame count, or 0 when
// its record is missing or does not pass through `thrower`, or when it has no more frames
// than `above` (the level it caused): a cause was thrown deeper on the same stack.
std::uint8_t print_level(const char* label, const std::exception& e, void (*thrower)(),
                         std::uint8_t above) noexcept {
  const auto r = trace::find(e);
  vtr::platform::print("%s%s\n", label, e.what());
  if (!r) {
    vtr::platform::print("  trace: none\n");
    return 0;
  }
  for (std::uint8_t i = 0; i < r->count; ++i)
    vtr::platform::print("  #%u 0x%lx\n", static_cast<unsigned>(i),
                         static_cast<unsigned long>(r->frames[i]));
  if (!passes(*r, thrower) || r->count <= above) {
    vtr::platform::print("  (not the trace of its throw)\n");
    return 0;
  }
  return r->count;
}

bool causes_case() noexcept {
  bool ok = false;
  try {
    serve_fn();
  } catch (const std::exception& outer) {
    const bool held = pool_in_use() == 3;
    const trace::cause middle = trace::cause_of(outer);
    const trace::cause inner =
        middle.exception != nullptr ? trace::cause_of(*middle.exception) : trace::cause{};
    const trace::cause none =
        inner.exception != nullptr ? trace::cause_of(*inner.exception) : trace::cause{};
    const bool shaped = dynamic_cast<const request_failed*>(&outer) != nullptr &&
                        dynamic_cast<const load_failed*>(middle.exception) != nullptr &&
                        dynamic_cast<const vtr::io_failure*>(inner.exception) != nullptr &&
                        !none.nested;
    if (shaped) {
      const std::uint8_t first = print_level("trace 1: ", outer, serve, 0);
      const std::uint8_t second = print_level("caused by: ", *middle.exception, load, first);
      const std::uint8_t third = print_level("caused by: ", *inner.exception, read_block, second);
      ok = first != 0 && second != 0 && third != 0;
      if (ok)
        vtr::platform::print("causes: three traces\n");
      // Each level named by the class it was made around (the ABI's type-info layout read
      // on this target's word size).
      const bool named = trace::made_around(outer) == typeid(request_failed) &&
                         trace::made_around(*middle.exception) == typeid(load_failed) &&
                         trace::made_around(*inner.exception) == typeid(vtr::io_failure);
      if (named)
        vtr::platform::print("causes: each named by its class\n");
      ok = ok && named;
    }
    if (!held)
      vtr::platform::print("causes: %u pool slots held while caught, wanted 3\n",
                           static_cast<unsigned>(pool_in_use()));
    ok = ok && held;
  }
  const bool released = pool_in_use() == 0;
  if (released)
    vtr::platform::print("causes: pool empty after the handler\n");
  return ok && released;
}

#if defined(VTR_THROW_DEFAULT_LIFETIME)
// The ordinary four-slot owner can retain three primaries and still make fresh and
// dependent throws. This complements the separate mandatory four-plus-eight fixture.
bool default_lifetime_case() noexcept {
  std::array<std::exception_ptr, 3> held;
  std::array<trace::record, 3> original;
  bool ok = true;
  for (std::size_t i = 0; i < held.size(); ++i) {
    try {
      read_block_fn();
    } catch (const vtr::io_failure& e) {
      held[i] = std::current_exception();
      const auto r = trace::find(e);
      if (!r || r->count == 0 || r->object != static_cast<const void*>(&e))
        return false;
      original[i] = *r;
    }
  }
  ok = ok && pool_in_use() == 3;
  for (int i = 0; i < 8; ++i) {
    try {
      read_block_fn();
    } catch (const vtr::io_failure& e) {
      const auto r = trace::find(e);
      ok = ok && r.has_value() && r->object == static_cast<const void*>(&e);
      ok = ok && pool_in_use() == 4;
    }
    ok = ok && pool_in_use() == 3;
  }
  void (*volatile rethrow_ptr)(std::exception_ptr) = std::rethrow_exception;
  for (std::size_t i = 0; i < held.size(); ++i) {
    try {
      rethrow_ptr(held[i]);
    } catch (const std::exception& e) {
      const auto r = trace::find(e);
      if (!r)
        return false;
      ok = ok && r->object == original[i].object && r->count == original[i].count;
      for (std::size_t at = 0; at < r->count; ++at)
        ok = ok && r->frames[at] == original[i].frames[at];
      ok = ok && pool_in_use() == 4;
    }
    ok = ok && pool_in_use() == 3;
  }
  held = {};
  ok = ok && pool_in_use() == 0;
  if (ok)
    vtr::platform::print("causes: default lifetime survives later throws\n");
  return ok;
}
#endif

} // namespace

int vtr::platform::app_main() noexcept {
  bool ok = causes_case();
#if defined(VTR_THROW_DEFAULT_LIFETIME)
  ok = default_lifetime_case() && ok;
#endif
  vtr::platform::print("throw causes %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}

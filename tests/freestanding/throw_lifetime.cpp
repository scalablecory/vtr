// Four retained primary exceptions and eight later throws on an explicitly five-slot
// runtime composition. Each dependent rethrow uses and releases the fifth slot.
#include <array>
#include <exception>
#include <vtr/cxxabi/abi.hpp>
#include <vtr/cxxabi/exception_slot.hpp>
#include <vtr/platform/platform.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace {
namespace trace = vtr::throw_trace;
struct image_error : std::exception {};
[[gnu::noinline]] void fresh_throw() { throw image_error{}; }
void (*volatile fresh_throw_fn)() = fresh_throw;
[[gnu::noinline]] void rethrow(std::exception_ptr ptr) { std::rethrow_exception(ptr); }
void (*volatile rethrow_fn)(std::exception_ptr) = rethrow;

bool exercise() {
  auto& state = vtr::cxxabi::configured_core_state<5>();
  std::array<std::exception_ptr, 4> held;
  std::array<trace::record, 4> original;
  bool ok = true;
  for (std::size_t i = 0; i < held.size(); ++i) {
    try {
      fresh_throw_fn();
    } catch (const image_error& e) {
      held[i] = std::current_exception();
      const auto r = trace::find(e);
      if (!r || r->count == 0 || r->object != static_cast<const void*>(&e))
        return false;
      original[i] = *r;
    }
  }
  ok = ok && state.pool.in_use() == 4;
  for (int i = 0; i < 8; ++i) {
    try {
      fresh_throw_fn();
    } catch (const std::exception& e) {
      ok = ok && trace::find(e).has_value() && state.pool.in_use() == 5;
    }
    ok = ok && state.pool.in_use() == 4;
  }
  for (std::size_t i = 0; i < held.size(); ++i) {
    try {
      rethrow_fn(held[i]);
    } catch (const std::exception& e) {
      const auto r = trace::find(e);
      if (!r)
        return false;
      ok = ok && r->object == original[i].object && r->count == original[i].count;
      for (std::size_t at = 0; at < r->count; ++at)
        ok = ok && r->frames[at] == original[i].frames[at];
      auto* dependent = vtr::cxxabi::record_of(state.caught.top());
      const auto slot = vtr::cxxabi::slot_of_exception<5>(vtr::cxxabi::object_of(dependent));
      ok = ok && dependent->primary != nullptr && slot.core == state.core && slot.index == i;
      ok = ok && state.pool.in_use() == 5;
    }
    ok = ok && state.pool.in_use() == 4;
  }
  held = {};
  ok = ok && state.pool.in_use() == 0;
  auto made = std::make_exception_ptr(image_error{});
  try {
    rethrow_fn(made);
  } catch (const std::exception& e) {
    ok = ok && !trace::find(e).has_value();
  }
  made = nullptr;
  return ok && state.pool.in_use() == 0;
}
} // namespace

int vtr::platform::app_main() noexcept {
  const bool ok = exercise();
  vtr::platform::print("throw lifetime %s\n", ok ? "ok" : "FAILED");
  return ok ? 0 : 1;
}

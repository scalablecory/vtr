// The __cxa_* layer (abi.hpp) over one core's state (runtime.hpp) and the level I unwinder
// (vtr/unwind/abi.hpp): throwing, catching, rethrowing, and the per-core states.
#include <array>
#include <cstddef>
#include <exception>
#include <optional>
#include <typeinfo>

#include <vtr/core/panic.hpp>
#include <vtr/cxxabi/detail/active_state.hpp>

#ifndef VTR_ALLOC_MAX_CPUS
#define VTR_ALLOC_MAX_CPUS 1
#endif

#if VTR_ALLOC_MAX_CPUS > 1
// The platform's index of the running core, below VTR_ALLOC_MAX_CPUS (the allocators'
// per-CPU state asks the same: platforms/uefi-common/src/runtime.cpp).
extern "C" unsigned vtr_cpu_index() noexcept;
#endif

namespace vtr::cxxabi {

namespace {

// The toolchain's core count: one state per core an image may run.
constexpr std::size_t max_cores = VTR_ALLOC_MAX_CPUS;

// All zero, so the array costs no image bytes (.bss): each state's `core` is set by its
// own core when it first asks for it, below.
constinit std::array<active_state, max_cores> states{};

} // namespace

#if defined(VTR_CXXABI_STRESS)
template <>
basic_core_state<5>& configured_core_state<5>() noexcept {
#else
core_state& this_core_state() noexcept {
#endif
#if VTR_ALLOC_MAX_CPUS > 1
  const unsigned core = vtr_cpu_index();
  VTR_ASSERT(core < max_cores);
  states[core].core = core; // only this core writes its state
  return states[core];
#else
  return states[0];
#endif
}

void native_cleanup(unwind::reason why, unwind::exception_header* header) noexcept {
  if (why != unwind::reason::foreign_exception_caught) {
    std::terminate();
  }
  active_state& state = active_core_state();
  record* r = record_of(header);
  if (r->primary != nullptr) {
    record* primary = r->primary;
    state.pool.put(r);
    r = primary;
  }
  if (release(state, r) == ref_outcome::wrong_core) {
    vtr::panic("an exception released on another core");
  }
}

void unhandled(active_state& state, unwind::exception_header* header) noexcept {
  (void)begin_catch(state, header);
  std::terminate();
}

} // namespace vtr::cxxabi

namespace __cxxabiv1 {

using vtr::cxxabi::active_core_state;
using vtr::cxxabi::active_state;
using vtr::unwind::exception_header;

extern "C" {

void* __cxa_allocate_exception(std::size_t size) noexcept {
  void* object = vtr::cxxabi::allocate_exception(active_core_state(), size);
  if (object == nullptr) {
    vtr::panic(size > vtr::cxxabi::object_capacity ? "exception object larger than a pool slot"
                                                   : "exception pool exhausted");
  }
  return object;
}

void __cxa_free_exception(void* object) noexcept {
  vtr::cxxabi::free_exception(active_core_state(), object);
}

__cxa_refcounted_exception* __cxa_init_primary_exception(void* object, std::type_info* type,
                                                         void (*destroy)(void*)) noexcept {
  return reinterpret_cast<__cxa_refcounted_exception*>( // NOLINT: an opaque handle
      vtr::cxxabi::init_primary(object, type, destroy));
}

void __cxa_throw(void* object, std::type_info* type, void (*destroy)(void*)) {
  active_state& state = active_core_state();
  exception_header* header =
      vtr::cxxabi::prepare_throw(state, object, type, destroy, &vtr::cxxabi::native_cleanup);
  (void)_Unwind_RaiseException(header);
  vtr::cxxabi::unhandled(state, header);
}

void* __cxa_get_exception_ptr(void* header) noexcept {
  auto* h = static_cast<exception_header*>(header);
  return vtr::cxxabi::is_native(h) ? vtr::cxxabi::record_of(h)->adjusted : h + 1;
}

void* __cxa_begin_catch(void* header) noexcept {
#if defined(VTR_UNWIND_EHABI)
  _Unwind_Complete(static_cast<exception_header*>(header)); // the propagation ended (7.3)
#endif
  const std::optional<void*> object =
      vtr::cxxabi::begin_catch(active_core_state(), static_cast<exception_header*>(header));
  if (!object.has_value()) {
    vtr::panic("caught-exception stack full");
  }
  return *object;
}

void __cxa_end_catch() { vtr::cxxabi::end_catch(active_core_state()); }

void __cxa_rethrow() {
  active_state& state = active_core_state();
  exception_header* header = vtr::cxxabi::prepare_rethrow(state);
  if (header == nullptr) {
    std::terminate(); // `throw;` with nothing caught ([except.throw]/9)
  }
  (void)_Unwind_Resume_or_Rethrow(header);
  vtr::cxxabi::unhandled(state, header);
}

std::type_info* __cxa_current_exception_type() noexcept {
  const vtr::cxxabi::record* r = vtr::cxxabi::current(active_core_state());
  return r == nullptr ? nullptr : static_cast<std::type_info*>(const_cast<void*>(r->type));
}

unsigned int __cxa_uncaught_exceptions() noexcept { return active_core_state().uncaught; }

void __cxa_call_terminate(void* header) noexcept {
  if (header != nullptr) {
    (void)vtr::cxxabi::begin_catch(active_core_state(), static_cast<exception_header*>(header));
  }
  std::terminate();
}

void __cxa_call_unexpected(void* header) { __cxa_call_terminate(header); }

} // extern "C"

} // namespace __cxxabiv1

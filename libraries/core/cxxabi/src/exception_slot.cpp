// The opt-in diagnostic identity of an exception's primary pool slot.
#include <vtr/core/panic.hpp>
#include <vtr/cxxabi/detail/active_state.hpp>
#include <vtr/cxxabi/exception_slot.hpp>

namespace vtr::cxxabi {

#if defined(VTR_CXXABI_STRESS)
template <>
exception_slot slot_of_exception<5>(void* object) noexcept {
#else
exception_slot slot_of_exception(void* object) noexcept {
#endif
  active_state& state = active_core_state();
  record* entry = record_of(object);
  VTR_ASSERT(state.pool.owns(entry));
  entry = primary_of(entry);
  VTR_ASSERT(entry->core == state.core);
  const std::size_t index = state.pool.index(entry);
  VTR_ASSERT(index < state.pool.capacity);
  return {state.core, index};
}

} // namespace vtr::cxxabi

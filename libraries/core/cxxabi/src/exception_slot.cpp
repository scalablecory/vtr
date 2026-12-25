// The opt-in diagnostic identity of an exception's primary record.
#include <vtr/core/panic.hpp>
#include <vtr/cxxabi/abi.hpp>
#include <vtr/cxxabi/exception_slot.hpp>

namespace vtr::cxxabi {

exception_slot slot_of_exception(void* object) noexcept {
  const core_state& state = this_core_state();
  const record* const entry = primary_of(record_of(object));
  VTR_ASSERT(entry->core == state.core);
  const std::size_t index = state.pool.index(entry);
  VTR_ASSERT(index < state.pool.capacity || entry->bytes != 0);
  return {state.core, index};
}

} // namespace vtr::cxxabi

// The pool identity of a live exception, for optional exception diagnostics. The
// implementation is a separate archive member: a runtime consumer that does not ask
// for this identity links none of it and keeps the same runtime state and throw path.
#pragma once

#include <cstddef>

namespace vtr::cxxabi {

// A primary exception's slot on the running core. A dependent names its primary's
// identity, so retaining an exception_ptr retains this identity through rethrows.
struct exception_slot {
  unsigned core;
  std::size_t index;
};

// Names a live native exception allocated by the running core's runtime. `object`
// must point immediately after its runtime record (a primary or a dependent), not a
// catch-adjusted base subobject. Violating ownership or core locality panics. Does
// not allocate, throw or alter runtime state. Available in no-OS images only.
[[nodiscard]] exception_slot slot_of_exception(void* object) noexcept;
// Explicitly provisioned runtime compositions use a capacity-encoded symbol. A capture
// built for a different pool capacity therefore fails to link.
template <std::size_t Capacity>
[[nodiscard]] exception_slot slot_of_exception(void* object) noexcept;

} // namespace vtr::cxxabi

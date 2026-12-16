// cause_of (causes.hpp): an archive member of its own, so a program reaches it, and the
// runtime's std::nested_exception, only when it asks for a cause.
#include <exception>
#include <vtr/throw_trace/causes.hpp>

namespace vtr::throw_trace {

cause cause_of(const std::exception& thrown) noexcept {
  const auto* nest = dynamic_cast<const std::nested_exception*>(&thrown);
  if (nest == nullptr)
    return {};
  const std::exception_ptr inner = nest->nested_ptr();
  if (!inner)
    return {};
  // The rethrow's object is the one the nest holds, not a copy, so the pointer stays valid
  // after the handler ends, as long as `thrown` (and so its nest) lives.
  try {
    std::rethrow_exception(inner);
  } catch (const std::exception& held) {
    return {.nested = true, .exception = &held};
  } catch (...) {
    return {.nested = true, .exception = nullptr};
  }
}

} // namespace vtr::throw_trace

// cause_of and made_around (causes.hpp): an archive member of its own, so a program reaches
// them, and the runtime's std::nested_exception, only when it asks for a cause.
#include <cstring>
#include <exception>
#include <string_view>
#include <typeinfo>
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

const std::type_info& made_around(const std::exception& thrown) noexcept {
  const std::type_info& type = typeid(thrown);
  // The mangled name of libstdc++'s std::_Nested_exception<T>: a class with two direct
  // bases, so its type-info is the ABI's __vmi_class_type_info, T its first base.
  constexpr std::string_view nest = "St17_Nested_exceptionI";
  if (!std::string_view(type.name()).starts_with(nest))
    return type;
  // The ABI's layout, read as bytes so neither runtime's declaration of the class is needed
  // (an image's is libraries/core/cxxabi's): std::type_info's vtable pointer and name, then
  // the flags and the base count (two unsigned ints), then each base's type-info pointer
  // and offset flags.
  const auto* bytes = reinterpret_cast<const unsigned char*>(&type);
  unsigned base_count = 0;
  std::memcpy(&base_count, bytes + 2 * sizeof(void*) + sizeof(unsigned), sizeof base_count);
  if (base_count != 2)
    return type;
  const std::type_info* first = nullptr;
  std::memcpy(&first, bytes + 2 * sizeof(void*) + 2 * sizeof(unsigned),
              sizeof(const std::type_info*));
  return first != nullptr ? *first : type;
}

} // namespace vtr::throw_trace

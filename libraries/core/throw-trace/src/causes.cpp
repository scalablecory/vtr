// cause_of and made_around (causes.hpp), and the printer's view of an exception: an archive
// member of its own, so a program reaches them, and the runtime's std::nested_exception, only
// when it asks for a cause or prints.
#include <cstring>
#include <exception>
#include <string_view>
#include <typeinfo>
#include <vtr/throw_trace/causes.hpp>
#include <vtr/throw_trace/printer.hpp>

namespace vtr::throw_trace {
namespace {

// The Base in the exception that `held` holds, as a handler for `const Base&` would get it,
// or null when it would not be called: the runtime's own test, without the throw. The pointer
// stays valid as long as the exception.
template <class Base>
const Base* as(const std::exception_ptr& held) noexcept {
  void* object = const_cast<void*>(detail::object_of(held));
  if (object == nullptr)
    return nullptr;
  constexpr unsigned outermost = 1; // __do_catch: not inside a pointer's type
  return typeid(Base).__do_catch(held.__cxa_exception_type(), &object, outermost)
             ? static_cast<const Base*>(object)
             : nullptr;
}

const std::type_info& made_around_type(const std::type_info& type) noexcept {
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

} // namespace

cause cause_of(const std::exception& thrown) noexcept {
  const auto* nest = dynamic_cast<const std::nested_exception*>(&thrown);
  if (nest == nullptr)
    return {};
  const std::exception_ptr inner = nest->nested_ptr();
  if (!inner)
    return {};
  // The object is the one the nest holds, so the pointer stays valid as long as `thrown`.
  return {.nested = true, .exception = as<std::exception>(inner)};
}

const std::type_info& made_around(const std::exception& thrown) noexcept {
  return made_around_type(typeid(thrown));
}

namespace detail {

const void* object_of(const std::exception_ptr& held) noexcept {
  // libstdc++'s exception_ptr, which libraries/core/cxxabi implements too, is the thrown
  // object's address.
  static_assert(sizeof(std::exception_ptr) == sizeof(void*));
  const void* object = nullptr;
  std::memcpy(&object, static_cast<const void*>(&held), sizeof object);
  return object;
}

view view_of(const std::exception_ptr& held) noexcept {
  const void* const object = object_of(held);
  if (object == nullptr)
    return {};
  return {.object = object,
          .type = &made_around_type(*held.__cxa_exception_type()),
          .exception = as<std::exception>(held),
          .nested = as<std::nested_exception>(held)};
}

view view_of(const std::exception& thrown) noexcept {
  return {.object = dynamic_cast<const void*>(&thrown),
          .type = &made_around(thrown),
          .exception = &thrown,
          .nested = dynamic_cast<const std::nested_exception*>(&thrown)};
}

} // namespace detail
} // namespace vtr::throw_trace

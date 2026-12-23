// cause_of and made_around (causes.hpp) on the Microsoft ABI. Both read what the compiler and
// the C++ runtime lay out, as bytes at the offsets that the toolset's own headers give
// (ehdata.h and rttidata.h, the 64-bit forms). The one layout no header gives is the first
// word of a std::exception_ptr. What was read is checked before it is used, and
// throw_trace_causes_test fails on a toolset that changed it.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <string_view>
#include <typeinfo>
#include <vtr/core/panic.hpp>
#include <vtr/throw_trace/causes.hpp>

namespace vtr::throw_trace {

static_assert(sizeof(void*) == 8, "the offsets are those of the 64-bit ABI");
static_assert(sizeof(std::exception_ptr) == 2 * sizeof(void*));

namespace {

template <class T>
T read(const std::byte* from, std::size_t offset) noexcept {
  T value;
  std::memcpy(&value, from + offset, sizeof value);
  return value;
}

// The object `held` keeps. A std::exception_ptr points to an EHExceptionRecord of its own,
// which points to the object.
const std::byte* object_in(const std::exception_ptr& held) noexcept {
  constexpr std::uint32_t cxx_exception = 0xE06D7363; // EH_EXCEPTION_NUMBER: "msc"
  constexpr std::size_t code = 0, parameters = 24, object = 40;
  const auto* const record = read<const std::byte*>(reinterpret_cast<const std::byte*>(&held), 0);
  VTR_ASSERT(record != nullptr && read<std::uint32_t>(record, code) == cxx_exception &&
             read<std::uint32_t>(record, parameters) == 4);
  return read<const std::byte*>(record, object);
}

} // namespace

cause cause_of(const std::exception& thrown) noexcept {
  const auto* nest = dynamic_cast<const std::nested_exception*>(&thrown);
  if (nest == nullptr)
    return {};
  const std::exception_ptr inner = nest->nested_ptr();
  if (!inner)
    return {};
  // The rethrow's object is a copy that ends with the handler. It only says where in the
  // object the std::exception is; the answer points into the nest's own object, which lives
  // as long as `thrown`.
  try {
    std::rethrow_exception(inner);
  } catch (const std::exception& copy) {
    const std::ptrdiff_t base = reinterpret_cast<const std::byte*>(&copy) -
                                static_cast<const std::byte*>(dynamic_cast<const void*>(&copy));
    const auto* const held = reinterpret_cast<const std::exception*>(object_in(inner) + base);
    VTR_ASSERT(typeid(*held) == typeid(copy));
    return {.nested = true, .exception = held};
  } catch (...) {
    return {.nested = true, .exception = nullptr};
  }
}

const std::type_info& made_around(const std::exception& thrown) noexcept {
  const std::type_info& type = typeid(thrown);
  // The mangled name of Microsoft's std::_With_nested<T&&, T>, a class with two direct bases:
  // T, then std::nested_exception.
  if (!std::string_view(type.raw_name()).starts_with(".?AU?$_With_nested@"))
    return type;
  // The word before a virtual table points to the class's _RTTICompleteObjectLocator. It and
  // what it leads to name each other by their distance from the image's start.
  const auto* const table = read<const std::byte*>(reinterpret_cast<const std::byte*>(&thrown), 0);
  const auto* const locator = read<const std::byte*>(table - sizeof(void*), 0);
  constexpr std::uint32_t relative = 1; // COL_SIG_REV1: with distances
  constexpr std::size_t signature = 0, hierarchy = 16, self = 20;
  if (read<std::uint32_t>(locator, signature) != relative)
    return type;
  const std::byte* const image = locator - read<std::int32_t>(locator, self);
  const std::byte* const classes = image + read<std::int32_t>(locator, hierarchy);
  // The class's own descriptor comes first, then its first base's.
  constexpr std::size_t base_count = 8, bases = 12;
  if (read<std::uint32_t>(classes, base_count) < 3)
    return type;
  const std::byte* const list = image + read<std::int32_t>(classes, bases);
  const std::byte* const first = image + read<std::int32_t>(list, sizeof(std::int32_t));
  return *reinterpret_cast<const std::type_info*>(image + read<std::int32_t>(first, 0));
}

} // namespace vtr::throw_trace

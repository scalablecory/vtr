// cause_of and made_around (causes.hpp) on the Microsoft ABI. Both read what the compiler and the
// C++ runtime lay out, as bytes at the offsets that the toolset's own headers give (ehdata.h and
// rttidata.h, the 64-bit forms). No header gives the layout of std::exception_ptr
// (microsoft_abi.hpp), and a runtime installed after the build can change it. So each step is
// checked before the pointer it gives is followed, and a check that fails gives a cause that is not
// named, never the program's end. throw_trace_causes_test fails on such a runtime.
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string_view>
#include <typeinfo>
#include <vtr/throw_trace/causes.hpp>
#include <vtr/throw_trace/microsoft_abi.hpp>

namespace vtr::throw_trace {
namespace {

using microsoft::read;

// The std::exception in the object `record` describes, or null when it has none that a
// handler could catch. The throw's _ThrowInfo lists each type a handler can catch the object
// as, and where in the object that type is. All but the record is the throwing compiler's.
const std::exception* exception_in(const std::byte* record) noexcept {
  const std::byte* const object = microsoft::object_of(record);
  const std::byte* const info = microsoft::info_of(record);
  const std::byte* const image = microsoft::image_of(record);
  if (object == nullptr || info == nullptr || image == nullptr)
    return nullptr;
  constexpr std::size_t types_at = 12;                                      // _ThrowInfo
  constexpr std::size_t type = 4, member = 8, table = 12, table_entry = 16; // _CatchableType
  const std::byte* const types = image + read<std::int32_t>(info, types_at);
  const auto count = read<std::int32_t>(types, 0);
  for (std::int32_t i = 1; i <= count; ++i) {
    const std::byte* const caught =
        image + read<std::int32_t>(types, static_cast<std::size_t>(i) * sizeof(std::int32_t));
    if (*reinterpret_cast<const std::type_info*>(image + read<std::int32_t>(caught, type)) !=
        typeid(std::exception))
      continue;
    const std::byte* base = object + read<std::int32_t>(caught, member);
    // A virtual base: its distance from the object's virtual base table is an entry there.
    if (const auto at = read<std::int32_t>(caught, table); at >= 0)
      base += at + read<std::int32_t>(read<const std::byte*>(object + at, 0),
                                      read<std::uint32_t>(caught, table_entry));
    return reinterpret_cast<const std::exception*>(base);
  }
  return nullptr;
}

} // namespace

// The answer points into the nest's own object, which lives as long as `thrown`. A rethrow
// would only give a copy here, which ends with its handler.
cause cause_of(const std::exception& thrown) noexcept {
  const auto* nest = dynamic_cast<const std::nested_exception*>(&thrown);
  if (nest == nullptr)
    return {};
  const std::exception_ptr inner = nest->nested_ptr();
  if (!inner)
    return {};
  const std::byte* const record = microsoft::record_of(&inner);
  return {.nested = true, .exception = record != nullptr ? exception_in(record) : nullptr};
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

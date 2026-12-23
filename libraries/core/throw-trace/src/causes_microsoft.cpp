// cause_of and made_around (causes.hpp) on the Microsoft ABI. Both read what the compiler and
// the C++ runtime lay out, as bytes at the offsets that the toolset's own headers give
// (ehdata.h and rttidata.h, the 64-bit forms). The one layout no header gives is that of
// std::exception_ptr, and a runtime installed after the build can change it. So each step is
// checked before the pointer it gives is followed, and a check that fails gives a cause that
// is not named, never the program's end. throw_trace_causes_test fails on such a runtime.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <string_view>
#include <typeinfo>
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

// The EHExceptionRecord `held` points to, or null where it holds something else. The two words
// of a std::exception_ptr point to the record and to the reference count, which is the
// allocation's start with the record right after it: a virtual table pointer and two counts.
const std::byte* record_of(const std::exception_ptr& held) noexcept {
  constexpr std::uintptr_t count_size = sizeof(void*) + 2 * sizeof(std::uint32_t);
  constexpr std::uint32_t cxx_exception = 0xE06D7363; // EH_EXCEPTION_NUMBER: "msc"
  constexpr std::uint32_t cxx_parameters = 4;         // EH_EXCEPTION_PARAMETERS
  constexpr std::uint32_t cxx_magic = 0x19930520;     // EH_MAGIC_NUMBER1
  constexpr std::size_t code = 0, parameters = 24, magic = 32;
  const auto* const words = reinterpret_cast<const std::byte*>(&held);
  const auto count = read<std::uintptr_t>(words, sizeof(void*));
  if (count == 0 || read<std::uintptr_t>(words, 0) != count + count_size)
    return nullptr;
  const auto* const record = read<const std::byte*>(words, 0);
  if (read<std::uint32_t>(record, code) != cxx_exception)
    return nullptr;
  if (read<std::uint32_t>(record, parameters) != cxx_parameters)
    return nullptr;
  if (read<std::uint32_t>(record, magic) != cxx_magic)
    return nullptr;
  return record;
}

// The std::exception in the object `record` describes, or null when it has none that a
// handler could catch. The throw's _ThrowInfo lists each type a handler can catch the object
// as, and where in the object that type is. All but the record is the throwing compiler's.
const std::exception* exception_in(const std::byte* record) noexcept {
  constexpr std::size_t object_at = 40, info_at = 48, image_at = 56;
  const auto* const object = read<const std::byte*>(record, object_at);
  const auto* const info = read<const std::byte*>(record, info_at);
  const auto* const image = read<const std::byte*>(record, image_at);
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
  const std::byte* const record = record_of(inner);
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

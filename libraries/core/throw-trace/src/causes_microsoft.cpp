// cause_of and made_around (causes.hpp), and the printer's view of an exception, on the
// Microsoft ABI. They read what the compiler and the C++ runtime lay out, as bytes at the
// offsets that the toolset's own headers give (ehdata.h and rttidata.h, the 64-bit forms). No
// header gives the layout of std::exception_ptr (microsoft_abi.hpp), and a runtime installed
// after the build can change it. So each step is checked before the pointer it gives is
// followed, and a check that fails gives a cause that is not named, never the program's end.
// throw_trace_causes_test fails on such a runtime.
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string_view>
#include <typeinfo>
#include <vtr/throw_trace/causes.hpp>
#include <vtr/throw_trace/microsoft_abi.hpp>
#include <vtr/throw_trace/printer.hpp>

namespace vtr::throw_trace {
namespace {

using microsoft::read;

// The types a handler can catch a thrown object as, from the _ThrowInfo of its throw: each a
// _CatchableType, the object's own type first. All but the record is the throwing compiler's.
class caught_as {
public:
  explicit caught_as(const std::byte* record) noexcept
      : caught_as(microsoft::object_of(record), microsoft::info_of(record),
                  microsoft::image_of(record)) {}
  caught_as(const std::byte* object, const std::byte* info, const std::byte* image) noexcept
      : object_(object), image_(image) {
    if (object_ == nullptr || info == nullptr || image_ == nullptr)
      return;
    constexpr std::size_t types_at = 12; // _ThrowInfo
    types_ = image_ + read<std::int32_t>(info, types_at);
    count_ = read<std::int32_t>(types_, 0);
  }

  // The object's own type, or null when its throw does not say.
  [[nodiscard]] const std::type_info* own() const noexcept {
    return count_ > 0 ? &type_of(entry(1)) : nullptr;
  }

  // The Base in the object, or null when a handler for it would not be called.
  template <class Base>
  [[nodiscard]] const Base* as() const noexcept {
    constexpr std::size_t member = 8, table = 12, table_entry = 16;
    for (std::int32_t i = 1; i <= count_; ++i) {
      const std::byte* const caught = entry(i);
      if (type_of(caught) != typeid(Base))
        continue;
      const std::byte* base = object_ + read<std::int32_t>(caught, member);
      // A virtual base: its distance from the object's virtual base table is an entry there.
      if (const auto at = read<std::int32_t>(caught, table); at >= 0)
        base += at + read<std::int32_t>(read<const std::byte*>(object_ + at, 0),
                                        read<std::uint32_t>(caught, table_entry));
      return reinterpret_cast<const Base*>(base);
    }
    return nullptr;
  }

private:
  [[nodiscard]] const std::byte* entry(std::int32_t i) const noexcept {
    return image_ + read<std::int32_t>(types_, static_cast<std::size_t>(i) * sizeof(std::int32_t));
  }
  [[nodiscard]] const std::type_info& type_of(const std::byte* caught) const noexcept {
    constexpr std::size_t type = 4;
    return *reinterpret_cast<const std::type_info*>(image_ + read<std::int32_t>(caught, type));
  }

  const std::byte* object_;
  const std::byte* image_;
  const std::byte* types_ = nullptr; // the count, then each type's distance from the image
  std::int32_t count_ = 0;
};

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
  return {.nested = true,
          .exception = record != nullptr ? caught_as(record).as<std::exception>() : nullptr};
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

namespace detail {

const void* object_of(const std::exception_ptr& held) noexcept {
  const std::byte* const record = microsoft::record_of(&held);
  return record != nullptr ? microsoft::object_of(record) : nullptr;
}

view view_of(const std::exception_ptr& held) noexcept {
  const std::byte* const record = microsoft::record_of(&held);
  if (record == nullptr)
    return {};
  return view_of_throw(microsoft::object_of(record), microsoft::info_of(record),
                       microsoft::image_of(record));
}

view view_of_throw(const void* object, const void* info, const void* image) noexcept {
  const caught_as types(static_cast<const std::byte*>(object), static_cast<const std::byte*>(info),
                        static_cast<const std::byte*>(image));
  if (types.own() == nullptr)
    return {};
  const auto* const exception = types.as<std::exception>();
  return {.object = object,
          .type = exception != nullptr ? &made_around(*exception) : types.own(),
          .exception = exception,
          .nested = types.as<std::nested_exception>()};
}

view view_of(const std::exception& thrown) noexcept {
  return {.object = dynamic_cast<const void*>(&thrown),
          .type = &made_around(thrown),
          .exception = &thrown,
          .nested = dynamic_cast<const std::nested_exception*>(&thrown)};
}

} // namespace detail

} // namespace vtr::throw_trace

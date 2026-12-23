// What throw-trace reads of the Microsoft C++ ABI: the record of a thrown exception, and the
// one that a std::exception_ptr holds. Read as bytes at the offsets of the 64-bit ABI, each
// checked before a pointer it gives is followed. For this component's Windows sources and the
// capture (hal/windows/throw-trace-windows), not for applications.
//
// A std::exception_ptr has the layout of a shared pointer: one word points to the record, the
// other to the count of references. An exception it holds lies with both in one allocation:
// the count (a virtual table pointer and two 32-bit counts), the record, the object. No header
// states that, and a runtime installed after the build can change it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>

namespace vtr::throw_trace::microsoft {

static_assert(sizeof(void*) == 8, "the offsets are those of the 64-bit ABI");
static_assert(sizeof(std::exception_ptr) == 2 * sizeof(void*));

// The T in the bytes `offset` after `from`, which need not be aligned.
template <class T>
[[nodiscard]] T read(const std::byte* from, std::size_t offset) noexcept {
  T value;
  std::memcpy(&value, from + offset, sizeof value);
  return value;
}

inline constexpr std::uint32_t cxx_exception = 0xE06D7363; // the code every C++ throw has
inline constexpr std::uint32_t cxx_parameters = 4;
inline constexpr std::uint32_t cxx_magic = 0x19930520;

// Whether `record` is of a C++ exception.
[[nodiscard]] inline bool is_cxx(const std::byte* record) noexcept {
  constexpr std::size_t code = 0, parameters = 24, magic = 32;
  return read<std::uint32_t>(record, code) == cxx_exception &&
         read<std::uint32_t>(record, parameters) == cxx_parameters &&
         read<std::uint32_t>(record, magic) == cxx_magic;
}

// The object of a record that is_cxx, the description of its throw (_ThrowInfo), and the image
// whose start that description's distances count from. A `throw;` has neither of the first two.
[[nodiscard]] inline const std::byte* object_of(const std::byte* record) noexcept {
  return read<const std::byte*>(record, 40);
}
[[nodiscard]] inline const std::byte* info_of(const std::byte* record) noexcept {
  return read<const std::byte*>(record, 48);
}
[[nodiscard]] inline const std::byte* image_of(const std::byte* record) noexcept {
  return read<const std::byte*>(record, 56);
}

// Where the number of owners is in a count of references.
inline constexpr std::size_t owners_at = sizeof(void*);

// The count of references that the exception_ptr at `held` points to, or null for an empty one.
[[nodiscard]] inline std::byte* count_of(const void* held) noexcept {
  return read<std::byte*>(static_cast<const std::byte*>(held), sizeof(void*));
}

// The record of the C++ exception that the exception_ptr at `held` holds, or null where it
// holds something else.
[[nodiscard]] inline const std::byte* record_of(const void* held) noexcept {
  constexpr std::size_t count_size = sizeof(void*) + 2 * sizeof(std::uint32_t);
  const std::byte* const count = count_of(held);
  const auto* const record = read<const std::byte*>(static_cast<const std::byte*>(held), 0);
  if (count == nullptr || record != count + count_size || !is_cxx(record))
    return nullptr;
  return record;
}

} // namespace vtr::throw_trace::microsoft

// The constant-time test's definition of crypto::detail::declassify (see
// vtr/crypto/detail/declassify.hpp): the value becomes defined for memcheck.
#pragma once

#include <cstddef>
#include <valgrind/memcheck.h>

namespace vtr::crypto::detail {
template <class T>
void declassify(T& v) noexcept {
  VALGRIND_MAKE_MEM_DEFINED(&v, sizeof v);
}
inline void declassify_bytes(const std::byte* p, std::size_t n) noexcept {
  VALGRIND_MAKE_MEM_DEFINED(p, n);
}
} // namespace vtr::crypto::detail

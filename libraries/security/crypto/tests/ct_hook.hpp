// The constant-time test's definition of crypto::detail::declassify (see
// vtr/crypto/detail/declassify.hpp): the value becomes defined for memcheck.
#pragma once

#include <valgrind/memcheck.h>

namespace vtr::crypto::detail {
template <class T>
void declassify(T& v) noexcept {
  VALGRIND_MAKE_MEM_DEFINED(&v, sizeof v);
}
} // namespace vtr::crypto::detail

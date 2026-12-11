// declassify(v): marks a value derived from secrets as public, at the few places where a
// public decision is made from one (an AEAD's accept or reject, a signature's validity,
// a rejection-sampling candidate's range) or where a result is public by definition (a
// public key, a signature). declassify_bytes does the same for a byte range.
// No-ops in the library. The constant-time test (tests/ct_test.cpp) compiles the sources
// with VTR_CRYPTO_CT_HOOK naming a header that defines them with valgrind's client
// requests, so memcheck checks everything except these named points.
#pragma once

#include <cstddef>

#if defined(VTR_CRYPTO_CT_HOOK)
#include VTR_CRYPTO_CT_HOOK
#else
namespace vtr::crypto::detail {
template <class T>
constexpr void declassify(T&) noexcept {}
constexpr void declassify_bytes(const std::byte*, std::size_t) noexcept {}
} // namespace vtr::crypto::detail
#endif

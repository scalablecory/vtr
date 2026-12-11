// declassify(v): marks a value derived from secrets as public, at the few places where a
// public decision is made from one (an AEAD's accept or reject, a signature's validity).
// A no-op in the library. The constant-time test (tests/ct_test.cpp) compiles the sources
// with VTR_CRYPTO_CT_HOOK naming a header that defines it with valgrind's client requests,
// so memcheck checks everything except these named points.
#pragma once

#if defined(VTR_CRYPTO_CT_HOOK)
#include VTR_CRYPTO_CT_HOOK
#else
namespace vtr::crypto::detail {
template <class T>
constexpr void declassify(T&) noexcept {}
} // namespace vtr::crypto::detail
#endif

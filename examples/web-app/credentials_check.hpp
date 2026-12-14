// The TLS builds' check of their compiled-in credentials (review M4R-7), included after the
// header VTR_WEB_APP_TLS_CREDENTIALS names. That header defines, in web_app::credentials,
// `test_only`, `chain` (DER certificates, leaf first, then its intermediates) and `key`
// (the leaf's P-256 scalar, big-endian); test_credentials.hpp documents the format.
//
// A shipped build refuses test credentials at compile time: their key is public. Only a
// test build (VTR_WEB_APP_TLS_TEST: web_app_uefi_tls_test, the twin) may use them. The
// refusal is itself tested (m1_tls_credentials_refused_*).
#pragma once

#include <array>
#include <cstddef>
#include <span>

#ifndef VTR_WEB_APP_TLS_TEST
static_assert(!web_app::credentials::test_only,
              "a shipped TLS build with the TEST credentials (their key is public): name a "
              "deployment's credentials header with VTR_WEB_APP_TLS_CREDENTIALS");
#endif
// Throwaway credentials (`web_app_credentials.py --throwaway` defines the macro in the
// header it writes) only in a build that asked for them by name (review M4RR-4): the
// option VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS (credentials.cmake). A throwaway header
// named as a deployment's is refused.
#if defined(VTR_WEB_APP_TLS_CREDENTIALS_ARE_THROWAWAY) && !defined(VTR_WEB_APP_TLS_TEST) &&        \
    !defined(VTR_WEB_APP_TLS_THROWAWAY_CREDENTIALS)
#error                                                                                             \
    "throwaway TLS credentials (no client trusts them) in a build that did not ask for them: name a deployment's credentials header with VTR_WEB_APP_TLS_CREDENTIALS"
#endif

namespace web_app {

// The compiled-in chain as the TLS configuration takes it.
inline constexpr std::size_t compiled_chain_length = std::size(credentials::chain);
inline std::array<std::span<const std::byte>, compiled_chain_length> compiled_chain() noexcept {
  std::array<std::span<const std::byte>, compiled_chain_length> c{};
  for (std::size_t i = 0; i < c.size(); ++i)
    c[i] = std::as_bytes(credentials::chain[i]);
  return c;
}
// The compiled-in key as the host's server takes it (web::tls_credentials).
inline std::span<const std::byte, 32> compiled_key() noexcept {
  return std::as_bytes(std::span<const std::uint8_t, 32>(credentials::key));
}

} // namespace web_app

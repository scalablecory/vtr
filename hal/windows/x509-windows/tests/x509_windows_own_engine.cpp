// Linked into every Windows program of this tree's tests, examples and benchmarks that stands on
// x509-windows (cmake/vtr.cmake, _vtr_guard_network): it ends a program that asks one of the
// machine's own engines for a certificate chain, before Windows is asked. The answer may add an
// authority to the machine's list, and a test changes nothing there. An engine that the program
// has made itself is asked.
//
// The function is called through an import pointer, which the linker takes from here instead of
// crypt32's import library; so this sees every call in the program, the library's own too.
#include "own_engine.hpp"
#include <cstdint>
#include <vtr/core/panic.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <wincrypt.h>

namespace vtr::x509::testing {
bool may_ask_for_a_chain(void* engine) noexcept {
  // Windows' names for its own engines are small numbers, and null is the first.
  return reinterpret_cast<std::uintptr_t>(engine) > 0xffff;
}
} // namespace vtr::x509::testing

namespace {
BOOL WINAPI checked(::HCERTCHAINENGINE engine, ::PCCERT_CONTEXT cert, ::LPFILETIME at,
                    ::HCERTSTORE beside, ::PCERT_CHAIN_PARA wanted, ::DWORD flags,
                    ::LPVOID reserved, ::PCCERT_CHAIN_CONTEXT* out) {
  if (!vtr::x509::testing::may_ask_for_a_chain(engine))
    vtr::panic("a test asked this machine's own engine for a certificate chain");
  static const auto real =
      reinterpret_cast<decltype(&::CertGetCertificateChain)>(reinterpret_cast<void*>(
          ::GetProcAddress(::GetModuleHandleW(L"crypt32.dll"), "CertGetCertificateChain")));
  return real(engine, cert, at, beside, wanted, flags, reserved, out);
}
} // namespace

extern "C" {
// The name the compiler gives the import pointer. Weak: web-client's
// tests/web_client_small_web_windows.cpp has an answer of its own.
extern decltype(&::CertGetCertificateChain)
    const vtr_import_chain __asm__("__imp_CertGetCertificateChain");
[[gnu::weak]] decltype(&::CertGetCertificateChain) const vtr_import_chain = &checked;
}

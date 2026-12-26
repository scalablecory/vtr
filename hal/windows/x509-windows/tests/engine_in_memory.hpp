// Windows' chain function over an engine of the program's own, whose only roots lie in a store
// that the program filled. It reads and changes nothing of the machine's.
#pragma once

#include "../src/stores.hpp"
#include <cstdlib>

// An engine that trusts one store and nothing of the machine's.
struct own_engine {
  ::HCERTCHAINENGINE handle = nullptr;
  explicit own_engine(const vtr::x509::windows::store& roots) {
    ::CERT_CHAIN_ENGINE_CONFIG config{};
    config.cbSize = sizeof config;
    config.dwFlags = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL;
    config.hExclusiveRoot = roots.get();
    // Without a handle the machine's own engine would be asked.
    if (::CertCreateCertificateChainEngine(&config, &handle) == 0 || handle == nullptr)
      std::abort();
  }
  own_engine(const own_engine&) = delete;
  own_engine& operator=(const own_engine&) = delete;
  ~own_engine() { ::CertFreeCertificateChainEngine(handle); }

  // What Windows has against `cert` as a server's at `now`, with the certificates of `beside`
  // to find the way: a set of CERT_TRUST_ bits, 0 for nothing.
  [[nodiscard]] ::DWORD faults_of(::PCCERT_CONTEXT cert, ::HCERTSTORE beside,
                                  ::FILETIME now) const {
    char for_servers[] = szOID_PKIX_KP_SERVER_AUTH;
    char* uses[] = {for_servers};
    ::CERT_CHAIN_PARA wanted{};
    wanted.cbSize = sizeof wanted;
    wanted.RequestedUsage = {USAGE_MATCH_TYPE_AND, {1, uses}};
    constexpr ::DWORD only_here = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL | CERT_CHAIN_DISABLE_AIA |
                                  CERT_CHAIN_DISABLE_AUTH_ROOT_AUTO_UPDATE;
    ::PCCERT_CHAIN_CONTEXT found = nullptr;
    if (::CertGetCertificateChain(handle, cert, &now, beside, &wanted, only_here, nullptr,
                                  &found) == 0)
      return ~::DWORD{0};
    const ::DWORD faults = found->TrustStatus.dwErrorStatus;
    ::CertFreeCertificateChain(found);
    return faults;
  }
};

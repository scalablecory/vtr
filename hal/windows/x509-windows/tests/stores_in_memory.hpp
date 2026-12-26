// Certificate stores in memory, which the tests fill: nothing here touches one of the machine's.
#pragma once

#include "../src/stores.hpp"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>

using octets = std::vector<std::byte>;

inline vtr::x509::windows::store in_memory() {
  return vtr::x509::windows::store(
      ::CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, nullptr));
}

// The certificate of `pem` in the store, to put a property on. Windows reads the PEM here, so
// one that x509 refuses goes in, too.
struct added {
  ::PCCERT_CONTEXT cert = nullptr;
  added(const vtr::x509::windows::store& in, std::string_view pem) {
    BYTE der[2048];
    ::DWORD size = sizeof der;
    REQUIRE(::CryptStringToBinaryA(pem.data(), static_cast<::DWORD>(pem.size()),
                                   CRYPT_STRING_BASE64HEADER, der, &size, nullptr, nullptr) != 0);
    REQUIRE(::CertAddEncodedCertificateToStore(in.get(), X509_ASN_ENCODING, der, size,
                                               CERT_STORE_ADD_ALWAYS, &cert) != 0);
  }
  added(const added&) = delete;
  added& operator=(const added&) = delete;
  ~added() { ::CertFreeCertificateContext(cert); }

  [[nodiscard]] vtr::x509::bytes der() const {
    return std::as_bytes(std::span(cert->pbCertEncoded, cert->cbCertEncoded));
  }

  // Windows' own mark beside the certificate: only for this purpose.
  void only_for(const char* purpose) const {
    char oid[64] = {};
    std::string_view(purpose).copy(oid, sizeof oid - 1);
    char* list[] = {oid};
    ::CERT_ENHKEY_USAGE uses{1, list};
    REQUIRE(::CertSetEnhancedKeyUsage(cert, &uses) != 0);
  }
  // Any of Windows' marks beside it (CERT_..._PROP_ID), as bytes.
  void mark(::DWORD kind, octets value) const {
    ::CRYPT_DATA_BLOB blob{static_cast<::DWORD>(value.size()),
                           reinterpret_cast<BYTE*>(value.data())};
    REQUIRE(::CertSetCertificateContextProperty(cert, kind, 0, &blob) != 0);
  }
};

// A time in seconds since 1970 as Windows keeps it.
inline octets filetime(vtr::x509::der::seconds at) {
  const auto ticks = static_cast<std::uint64_t>(at + 11'644'473'600) * 10'000'000;
  octets out(sizeof ticks);
  std::memcpy(out.data(), &ticks, sizeof ticks);
  return out;
}

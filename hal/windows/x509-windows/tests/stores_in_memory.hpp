// Certificate stores in memory, which the tests fill: nothing here touches one of the machine's.
#pragma once

#include "../src/stores.hpp"
#include <cstddef>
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
  // Its trust ends `days` from now.
  void ends_in(int days) const {
    ::FILETIME now;
    ::GetSystemTimeAsFileTime(&now);
    ::ULARGE_INTEGER at{{now.dwLowDateTime, now.dwHighDateTime}};
    at.QuadPart += static_cast<::ULONGLONG>(days * 864'000'000'000LL);
    ::FILETIME end{at.LowPart, at.HighPart};
    ::CRYPT_DATA_BLOB blob{sizeof end, reinterpret_cast<BYTE*>(&end)};
    REQUIRE(::CertSetCertificateContextProperty(cert, CERT_DISALLOWED_FILETIME_PROP_ID, 0, &blob) !=
            0);
  }
};

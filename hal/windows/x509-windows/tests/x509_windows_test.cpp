// anchors_of on stores in memory that the test fills, and system_anchors on this Windows' own.
#include "../src/stores.hpp"
#include "roots.hpp"
#include <cstdio>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using x509::anchors_error;
using x509::windows::anchors_of;
using x509::windows::store;

namespace {

store in_memory() {
  return store(::CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, nullptr));
}

// The certificate of `pem` in the store, to put a property on. Windows reads the PEM here, so
// one that x509 refuses goes in, too.
struct added {
  ::PCCERT_CONTEXT cert = nullptr;
  added(const store& in, std::string_view pem) {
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

// How many are found, or -1 for state_conflict (no_list), -2 for out_of_space (too_large).
int found(const store& trusted, const store& untrusted) {
  try {
    const auto anchors = anchors_of(trusted.get(), untrusted.get());
    return static_cast<int>(anchors.certificates().size());
  } catch (const state_conflict& e) {
    return e.is(anchors_error::no_list) ? -1 : -9;
  } catch (const out_of_space& e) {
    return e.is(anchors_error::too_large) ? -2 : -9;
  }
}

} // namespace

TEST_CASE("x509-windows: a certificate without marks is an anchor, one for clients is not") {
  const store trusted = in_memory(), none = in_memory();
  const added client(trusted, client_root);
  CHECK_EQ(found(trusted, none), -1);
  const added good(trusted, good_root);
  CHECK_EQ(found(trusted, none), 1);
}

TEST_CASE("x509-windows: what Windows marks as not for servers is no anchor") {
  const store none = in_memory();
  for (const auto& [purpose, count] :
       {std::pair{szOID_PKIX_KP_CLIENT_AUTH, -1}, std::pair{szOID_PKIX_KP_SERVER_AUTH, 1},
        std::pair{szOID_ANY_ENHANCED_KEY_USAGE, 1}}) {
    const store trusted = in_memory();
    const added cert(trusted, good_root);
    cert.only_for(purpose);
    CHECK_EQ(found(trusted, none), count);
  }
  // An empty list of purposes stands for none.
  const store trusted = in_memory();
  const added cert(trusted, good_root);
  ::CERT_ENHKEY_USAGE nothing{0, nullptr};
  REQUIRE(::CertSetEnhancedKeyUsage(cert.cert, &nothing) != 0);
  CHECK_EQ(found(trusted, none), -1);
}

TEST_CASE("x509-windows: an authority whose trust has ended is no anchor, before that it is") {
  const store none = in_memory();
  for (const auto& [days, count] : {std::pair{-1, -1}, std::pair{1, 1}}) {
    const store trusted = in_memory();
    const added cert(trusted, good_root);
    cert.ends_in(days);
    CHECK_EQ(found(trusted, none), count);
  }
}

TEST_CASE("x509-windows: what is in the untrusted store is no anchor") {
  const store trusted = in_memory(), untrusted = in_memory(), other = in_memory();
  const added good(trusted, good_root), bad(untrusted, good_root), else_where(other, strange_root);
  CHECK_EQ(found(trusted, untrusted), -1);
  CHECK_EQ(found(trusted, other), 1);
}

TEST_CASE("x509-windows: one that x509 does not read costs none of the others, and is counted") {
  const store trusted = in_memory(), none = in_memory();
  const added first(trusted, good_root), strange(trusted, strange_root), last(trusted, good_root);
  const auto anchors = anchors_of(trusted.get(), none.get());
  CHECK_EQ(anchors.certificates().size(), 2u);
  CHECK_EQ(anchors.left_out(), 1u);
}

TEST_CASE("x509-windows: the limit of certificates holds, at its value and one over") {
  const store trusted = in_memory(), none = in_memory();
  for (std::size_t i = 0; i < x509::max_pem_certificates; ++i)
    const added one(trusted, good_root);
  CHECK_EQ(found(trusted, none), static_cast<int>(x509::max_pem_certificates));
  const added one_more(trusted, good_root);
  CHECK_EQ(found(trusted, none), -2);
}

TEST_CASE("x509-windows: this Windows' own list is read") {
  const auto anchors = x509::system_anchors();
  CHECK(anchors.certificates().size() > 5);
  CHECK(anchors.left_out() * 5 <= anchors.certificates().size());
  std::printf("read: %zu, left out: %zu.\n", anchors.certificates().size(), anchors.left_out());
}

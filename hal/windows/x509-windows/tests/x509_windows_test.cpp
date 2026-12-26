// anchors_of on stores in memory that the test fills, and system_anchors on this Windows' own.
#include "../src/stores.hpp"
#include "hashed.hpp"
#include <cstdio>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/x509/testing/made_list.hpp>

using namespace vtr;
using x509::anchors_error;
using x509::testing::made_list;
using x509::windows::anchors_of;
using x509::windows::distrusted;
using x509::windows::store;
using octets = made_list::octets;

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

octets of_hex(std::string_view hex) {
  const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
  octets out(hex.size() / 2);
  for (std::size_t i = 0; i < out.size(); ++i)
    out[i] = static_cast<std::byte>(digit(hex[2 * i]) * 16 + digit(hex[2 * i + 1]));
  return out;
}
x509::bytes der_of(const added& one) {
  return std::as_bytes(std::span(one.cert->pbCertEncoded, one.cert->cbCertEncoded));
}

// Puts a list into the store, as an administrator does with certutil.
void put(const store& in, const made_list& list) {
  const auto all = list.bytes();
  REQUIRE(::CertAddEncodedCTLToStore(in.get(), X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                                     reinterpret_cast<const BYTE*>(all.data()),
                                     static_cast<::DWORD>(all.size()), CERT_STORE_ADD_ALWAYS,
                                     nullptr) != 0);
}

// What the failure is that a set of distrusted ones makes, or "none".
std::string refusal(::HCERTSTORE in, octets list) {
  try {
    const distrusted set(in, std::move(list));
    return "none";
  } catch (const io_failure& e) {
    return e.is(anchors_error::distrusted_unknown)      ? "unknown"
           : e.is(anchors_error::distrusted_unreadable) ? "unreadable"
                                                        : "another";
  }
}

// How many are found, or -1 for state_conflict (no_list), -2 for out_of_space (too_large).
int found(const store& trusted, const store& untrusted, octets list = {}) {
  try {
    const auto anchors = anchors_of(trusted.get(), distrusted(untrusted.get(), std::move(list)));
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
  const auto anchors = anchors_of(trusted.get(), distrusted(none.get(), {}));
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

TEST_CASE("x509-windows: a list names a certificate by its key and by its signature's hash") {
  const store all = in_memory(), none = in_memory();
  for (const hashed& one : some_hashed) {
    std::printf("%s\n", one.what);
    const added cert(all, one.pem);
    const auto named_by = [&](const char* hex) {
      const distrusted set(none.get(), made_list{.entries = {of_hex(hex)}}.bytes());
      return set.names(der_of(cert));
    };
    CHECK(named_by(one.key));
    if (*one.signature != 0)
      CHECK(named_by(one.signature));
    CHECK(!named_by("00000000000000000000000000000000"));
    CHECK(!named_by("0000000000000000000000000000000000000000"));
  }
  // What is no certificate is not believed.
  const distrusted set(none.get(), {});
  CHECK(set.names(of_hex("3000")));
  const added good(all, good_root);
  CHECK(!set.names(der_of(good)));
}

TEST_CASE("x509-windows: a hash that somebody wrote beside a certificate hides nothing") {
  const store trusted = in_memory(), none = in_memory();
  const added good(trusted, good_root);
  BYTE other[16] = {1};
  ::CRYPT_DATA_BLOB blob{sizeof other, other};
  REQUIRE(::CertSetCertificateContextProperty(good.cert, CERT_SUBJECT_PUBLIC_KEY_MD5_HASH_PROP_ID,
                                              0, &blob) != 0);
  const made_list list{.entries = {of_hex(some_hashed[4].key)}};
  CHECK_EQ(found(trusted, none), 1);
  CHECK_EQ(found(trusted, none, list.bytes()), -1);
}

TEST_CASE("x509-windows: a list in the store of the untrusted counts, beside the registry's") {
  const store trusted = in_memory(), untrusted = in_memory();
  const added good(trusted, good_root);
  const made_list nobody{.entries = {octets(16)}};
  put(untrusted, nobody);
  CHECK_EQ(found(trusted, untrusted, nobody.bytes()), 1);
  put(untrusted, {.entries = {of_hex(some_hashed[4].key)}});
  CHECK_EQ(found(trusted, untrusted, nobody.bytes()), -1);
  CHECK_EQ(found(trusted, untrusted), -1);
}

TEST_CASE("x509-windows: a list that is damaged or of an unknown kind is a failure") {
  const store none = in_memory(), strange = in_memory();
  CHECK_EQ(refusal(none.get(), {}), "none");
  CHECK_EQ(refusal(none.get(), made_list{.entries = {octets(16)}}.bytes()), "none");
  CHECK_EQ(refusal(none.get(), made_list{.entries = {octets(24)}}.bytes()), "unknown");
  CHECK_EQ(refusal(none.get(), of_hex("3000")), "unreadable");
  put(strange, {.entries = {octets(24)}});
  CHECK_EQ(refusal(strange.get(), {}), "unknown");
}

TEST_CASE("x509-windows: a value of the registry that is not there, or of another type") {
  using x509::windows::read_registry;
  constexpr const wchar_t* version = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
  CHECK(read_registry(HKEY_LOCAL_MACHINE, L"SOFTWARE\\vtr\\nothing here", L"x").empty());
  CHECK(read_registry(HKEY_LOCAL_MACHINE, version, L"vtr: no such value").empty());
  CHECK(read_registry(HKEY_LOCAL_MACHINE, version, L"DigitalProductId").size() > 16);
  bool refused = false;
  try {
    (void)read_registry(HKEY_LOCAL_MACHINE, version, L"ProductName"); // a text
  } catch (const io_failure& e) {
    refused = e.is(anchors_error::distrusted_unreadable);
  }
  CHECK(refused);
}

TEST_CASE("x509-windows: the list keeps what was distrusted when it was read, and moves") {
  const store trusted = in_memory(), untrusted = in_memory();
  const added good(trusted, good_root), strange(untrusted, strange_root);
  x509::certificate_list list = anchors_of(trusted.get(), distrusted(untrusted.get(), {}));
  list.keep(std::make_unique<distrusted>(
      untrusted.get(), made_list{.entries = {of_hex(some_hashed[1].key)}}.bytes()));
  const x509::certificate_list moved = std::move(list);
  const added other(trusted, p384_root);
  const auto by_list = x509::parse_trust_anchor(der_of(other));
  REQUIRE(by_list.has_value());
  CHECK(moved.distrusts(*by_list));
  CHECK(!moved.distrusts(moved.certificates()[0]));
  x509::certificate in_store;
  in_store.der = der_of(strange);
  CHECK(moved.distrusts(in_store));
}

TEST_CASE("x509-windows: this Windows' own list is read, and none of it is distrusted") {
  const auto anchors = x509::system_anchors();
  REQUIRE(anchors.system() != nullptr);
  for (const auto& one : anchors.certificates())
    CHECK(!anchors.distrusts(one));
  x509::certificate broken;
  CHECK(anchors.distrusts(broken));
  CHECK(anchors.certificates().size() > 5);
  CHECK(anchors.left_out() * 5 <= anchors.certificates().size());
  std::printf("read: %zu, left out: %zu.\n", anchors.certificates().size(), anchors.left_out());
}

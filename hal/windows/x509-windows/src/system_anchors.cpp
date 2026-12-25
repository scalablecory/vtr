// system_anchors over the certificate stores of CryptoAPI; contracts in
// vtr/x509/system_anchors.hpp and stores.hpp.
#include "stores.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace vtr::x509 {

namespace windows {

namespace {

// Whether a list of purposes has the one of a server, or the one that stands for all.
bool names_servers(const ::CERT_ENHKEY_USAGE& uses) {
  for (::DWORD i = 0; i < uses.cUsageIdentifier; ++i) {
    const std::string_view use = uses.rgpszUsageIdentifier[i];
    if (use == szOID_PKIX_KP_SERVER_AUTH || use == szOID_ANY_ENHANCED_KEY_USAGE)
      return true;
  }
  return false;
}

// What the certificate says and what Windows has written beside it, together.
bool for_servers(::PCCERT_CONTEXT cert) {
  ::DWORD size = 0;
  if (::CertGetEnhancedKeyUsage(cert, 0, nullptr, &size) == 0)
    return false;
  std::vector<std::uint64_t> room(size / 8 + 1); // aligned for the pointers in it
  const auto uses = reinterpret_cast<::CERT_ENHKEY_USAGE*>(room.data());
  if (::CertGetEnhancedKeyUsage(cert, 0, uses, &size) == 0)
    return false;
  // An empty list is for everything when nothing was said, which this code tells, else for
  // nothing.
  if (uses->cUsageIdentifier == 0)
    return ::GetLastError() == static_cast<::DWORD>(CRYPT_E_NOT_FOUND);
  return names_servers(*uses);
}

// Windows can end its trust from a day on. It may do so for some purposes only, and this
// takes it for all of them.
bool trust_has_ended(::PCCERT_CONTEXT cert) {
  ::FILETIME end{}, now{};
  ::DWORD size = sizeof end;
  if (::CertGetCertificateContextProperty(cert, CERT_DISALLOWED_FILETIME_PROP_ID, &end, &size) == 0)
    return false;
  ::GetSystemTimeAsFileTime(&now);
  return ::CompareFileTime(&end, &now) <= 0;
}

bool is_in(::HCERTSTORE store, ::PCCERT_CONTEXT cert) {
  const ::PCCERT_CONTEXT found =
      ::CertFindCertificateInStore(store, X509_ASN_ENCODING, 0, CERT_FIND_EXISTING, cert, nullptr);
  if (found == nullptr)
    return false;
  ::CertFreeCertificateContext(found);
  return true;
}

// Frees the certificate at hand when a throw ends the walk; each step frees the one before.
struct walk {
  ::HCERTSTORE store;
  ::PCCERT_CONTEXT at = nullptr;
  walk(const walk&) = delete;
  walk& operator=(const walk&) = delete;
  explicit walk(::HCERTSTORE s) noexcept : store(s) {}
  ~walk() {
    if (at != nullptr)
      ::CertFreeCertificateContext(at);
  }
  bool next() noexcept {
    at = ::CertEnumCertificatesInStore(store, at);
    return at != nullptr;
  }
};

} // namespace

certificate_list anchors_of(::HCERTSTORE trusted, ::HCERTSTORE untrusted) {
  certificate_list found;
  for (walk each(trusted); each.next();) {
    if (!for_servers(each.at) || trust_has_ended(each.at) || is_in(untrusted, each.at))
      continue;
    if (found.certificates().size() == max_pem_certificates)
      raise<out_of_space>(anchors_error::too_large);
    if (!found.add(std::as_bytes(std::span(each.at->pbCertEncoded, each.at->cbCertEncoded))))
      found.leave_one_out();
  }
  if (found.certificates().empty())
    raise<state_conflict>(anchors_error::no_list);
  return found;
}

} // namespace windows

certificate_list system_anchors() {
  const windows::store trusted(::CertOpenSystemStoreW(0, L"ROOT"));
  const windows::store untrusted(::CertOpenSystemStoreW(0, L"Disallowed"));
  // Without the second one, what is not trusted could not be told.
  if (trusted.get() == nullptr || untrusted.get() == nullptr)
    raise<io_failure>(anchors_error::unreadable);
  return windows::anchors_of(trusted.get(), untrusted.get());
}

} // namespace vtr::x509

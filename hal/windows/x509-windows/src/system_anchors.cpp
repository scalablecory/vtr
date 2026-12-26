// system_anchors over the certificate stores of CryptoAPI; contracts in
// vtr/x509/system_anchors.hpp and stores.hpp.
#include "stores.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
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

// The same over the lists of a store.
struct list_walk {
  ::HCERTSTORE store;
  ::PCCTL_CONTEXT at = nullptr;
  list_walk(const list_walk&) = delete;
  list_walk& operator=(const list_walk&) = delete;
  explicit list_walk(::HCERTSTORE s) noexcept : store(s) {}
  ~list_walk() {
    if (at != nullptr)
      ::CertFreeCTLContext(at);
  }
  bool next() noexcept {
    at = ::CertEnumCTLsInStore(store, at);
    return at != nullptr;
  }
};

// Whether that is why Windows gives no hash of a certificate's signature: the signature is
// over no hash (Ed25519) or over one that Windows does not have, so its list has none either.
bool has_no_hash(::DWORD why) noexcept {
  return why == static_cast<::DWORD>(NTE_BAD_ALGID) ||
         why == static_cast<::DWORD>(CRYPT_E_UNKNOWN_ALGO);
}

} // namespace

std::vector<std::byte> read_registry(::HKEY root, const wchar_t* key, const wchar_t* value) {
  std::vector<std::byte> bytes;
  for (;;) { // until a size that was told is still enough: Windows may write in between
    auto size = static_cast<::DWORD>(bytes.size());
    const ::LSTATUS got = ::RegGetValueW(root, key, value, RRF_RT_REG_BINARY, nullptr,
                                         bytes.empty() ? nullptr : bytes.data(), &size);
    if (got == ERROR_FILE_NOT_FOUND)
      return {};
    if ((got != ERROR_SUCCESS && got != ERROR_MORE_DATA) || size == 0 || size > max_pem_text)
      raise<io_failure>(anchors_error::distrusted_unreadable);
    const bool whole = got == ERROR_SUCCESS && !bytes.empty();
    bytes.resize(size);
    if (whole)
      return bytes;
  }
}

distrusted::distrusted(::HCERTSTORE untrusted, std::vector<std::byte> list)
    : untrusted_(::CertDuplicateStore(untrusted)) {
  if (!list.empty())
    add(std::move(list));
  // An administrator without a way to Microsoft puts the same list into the store.
  for (list_walk each(untrusted); each.next();) {
    const auto encoded = std::as_bytes(std::span(each.at->pbCtlEncoded, each.at->cbCtlEncoded));
    add({encoded.begin(), encoded.end()});
  }
}

void distrusted::add(std::vector<std::byte> list) {
  const auto read = distrust_list::parse(list);
  if (!read)
    raise<io_failure>(read.error() == error::unsupported_list
                          ? anchors_error::distrusted_unknown
                          : anchors_error::distrusted_unreadable);
  lists_.push_back(*read);
  owned_.push_back(std::move(list)); // the bytes stay where the list looks
}

bool distrusted::names(bytes der) const noexcept {
  // A context of its own: one from a store can have hashes that somebody wrote beside it.
  const ::PCCERT_CONTEXT cert =
      ::CertCreateCertificateContext(X509_ASN_ENCODING, reinterpret_cast<const ::BYTE*>(der.data()),
                                     static_cast<::DWORD>(der.size()));
  if (cert == nullptr)
    return true;
  bool found = is_in(untrusted_.get(), cert);
  if (!found && !lists_.empty()) {
    for (const ::DWORD kind : {::DWORD{CERT_SUBJECT_PUBLIC_KEY_MD5_HASH_PROP_ID},
                               ::DWORD{CERT_SIGNATURE_HASH_PROP_ID}}) {
      std::byte room[64];
      ::DWORD size = sizeof room;
      if (::CertGetCertificateContextProperty(cert, kind, room, &size) != 0) {
        for (const distrust_list& list : lists_)
          found = found || list.names(std::span(room).first(size));
      } else if (kind != CERT_SIGNATURE_HASH_PROP_ID || !has_no_hash(::GetLastError())) {
        found = true;
      }
    }
  }
  ::CertFreeCertificateContext(cert);
  return found;
}

certificate_list anchors_of(::HCERTSTORE trusted, const distrusted& untrusted) {
  certificate_list found;
  for (walk each(trusted); each.next();) {
    const auto der = std::as_bytes(std::span(each.at->pbCertEncoded, each.at->cbCertEncoded));
    if (!for_servers(each.at) || trust_has_ended(each.at) || untrusted.names(der))
      continue;
    if (found.certificates().size() == max_pem_certificates)
      raise<out_of_space>(anchors_error::too_large);
    if (!found.add(der))
      found.leave_one_out();
  }
  if (found.certificates().empty())
    raise<state_conflict>(anchors_error::no_list);
  return found;
}

} // namespace windows

certificate_list system_anchors() {
  const windows::store trusted(::CertOpenSystemStoreW(0, L"ROOT"));
  if (trusted.get() == nullptr)
    raise<io_failure>(anchors_error::unreadable);
  const windows::store untrusted(::CertOpenSystemStoreW(0, L"Disallowed"));
  if (untrusted.get() == nullptr)
    raise<io_failure>(anchors_error::distrusted_unreadable);
  // Where Windows keeps the list that it fetches from Microsoft (wincrypt.h).
  auto refused = std::make_unique<const windows::distrusted>(
      untrusted.get(),
      windows::read_registry(HKEY_LOCAL_MACHINE, CERT_AUTO_UPDATE_LOCAL_MACHINE_REGPATH,
                             CERT_DISALLOWED_CERT_AUTO_UPDATE_ENCODED_CTL_VALUE_NAME));
  certificate_list found = windows::anchors_of(trusted.get(), *refused);
  found.keep(std::move(refused));
  return found;
}

} // namespace vtr::x509

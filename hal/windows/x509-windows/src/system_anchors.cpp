// system_anchors over the certificate stores of CryptoAPI; contracts in
// vtr/x509/system_anchors.hpp and stores.hpp.
#include "stores.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace vtr::x509 {

namespace windows {

namespace {

constexpr der::seconds from_1601_to_1970 = 11'644'473'600; // Windows counts from 1601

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

// The value that Windows has written beside a certificate, or nothing. One without a byte is
// the same as none to Windows, and it is met on real roots. One that is there and cannot be
// had is one byte, which stands for no date and for no list.
std::vector<std::byte> mark_of(::PCCERT_CONTEXT cert, ::DWORD kind) {
  ::DWORD size = 0;
  if (::CertGetCertificateContextProperty(cert, kind, nullptr, &size) == 0)
    return {};
  std::vector<std::byte> value(size);
  const bool got = ::CertGetCertificateContextProperty(cert, kind, value.data(), &size) != 0;
  value.resize(got ? size : 1);
  return value;
}

// The end of Windows' trust in an authority. Its date does not matter: asked for a server,
// Windows refuses such a chain also before that day.
bool trust_has_ended(::PCCERT_CONTEXT cert) {
  return !mark_of(cert, CERT_DISALLOWED_FILETIME_PROP_ID).empty();
}

constexpr der::seconds never = INT64_MIN, whenever = INT64_MAX;

// Until when a server's certificate must have been issued for Windows to trust `cert` for it.
der::seconds issued_until(::PCCERT_CONTEXT cert) {
  const std::vector<std::byte> date = mark_of(cert, CERT_NOT_BEFORE_FILETIME_PROP_ID);
  if (date.empty())
    return whenever;
  // The purposes that the date is for; it is for all when none is named or they cannot be read.
  // Windows does not take the purpose that stands for all as one of them.
  const std::vector<std::byte> encoded = mark_of(cert, CERT_NOT_BEFORE_ENHKEY_USAGE_PROP_ID);
  ::DWORD size = 0;
  const auto decode = [&](void* into) {
    return ::CryptDecodeObject(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE,
                               reinterpret_cast<const ::BYTE*>(encoded.data()),
                               static_cast<::DWORD>(encoded.size()), 0, into, &size) != 0;
  };
  if (!encoded.empty() && decode(nullptr)) {
    std::vector<std::uint64_t> room(size / 8 + 1); // aligned for the pointers in it
    if (decode(room.data())) {
      const auto& uses = *reinterpret_cast<const ::CERT_ENHKEY_USAGE*>(room.data());
      bool of_servers = uses.cUsageIdentifier == 0;
      for (::DWORD i = 0; i < uses.cUsageIdentifier; ++i)
        of_servers = of_servers ||
                     std::string_view(uses.rgpszUsageIdentifier[i]) == szOID_PKIX_KP_SERVER_AUTH;
      if (!of_servers)
        return whenever;
    }
  }
  ::FILETIME at;
  if (date.size() != sizeof at)
    return never;
  std::memcpy(&at, date.data(), sizeof at);
  const std::uint64_t ticks = (std::uint64_t{at.dwHighDateTime} << 32) | at.dwLowDateTime;
  return static_cast<der::seconds>(ticks / 10'000'000) - from_1601_to_1970;
}

bool is_in(::HCERTSTORE store, ::DWORD by, const void* what) {
  const ::PCCERT_CONTEXT found =
      ::CertFindCertificateInStore(store, X509_ASN_ENCODING, 0, by, what, nullptr);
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
  // The same over those that CertFindCertificateInStore finds.
  bool next(::DWORD by, const void* what) noexcept {
    at = ::CertFindCertificateInStore(store, X509_ASN_ENCODING, 0, by, what, at);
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

bytes der_of(::PCCERT_CONTEXT cert) noexcept {
  return std::as_bytes(std::span(cert->pbCertEncoded, cert->cbCertEncoded));
}

// Whether a root of Windows' is an authority for servers here, for some at least.
bool is_anchor(::PCCERT_CONTEXT root, const distrusted& untrusted) {
  return for_servers(root) && !trust_has_ended(root) && !untrusted.names(der_of(root));
}

// Until when a server's certificate must have been issued for a root in the list to count for
// it; `never` for a root that the list leaves out. A store can have the same root twice, each
// with marks of its own: the strictest count.
der::seconds listed_until(::HCERTSTORE trusted, ::PCCERT_CONTEXT root,
                          const distrusted& untrusted) {
  der::seconds until = whenever;
  for (walk each(trusted); each.next(CERT_FIND_EXISTING, root);) {
    // One that Windows trusts for some names only is left to Windows, which is asked for it.
    if (!is_anchor(each.at, untrusted) ||
        !mark_of(each.at, CERT_ROOT_PROGRAM_NAME_CONSTRAINTS_PROP_ID).empty())
      return never;
    until = std::min(until, issued_until(each.at));
  }
  return until;
}

::PCCERT_CONTEXT context_of(bytes der) noexcept {
  return ::CertCreateCertificateContext(X509_ASN_ENCODING,
                                        reinterpret_cast<const ::BYTE*>(der.data()),
                                        static_cast<::DWORD>(der.size()));
}

// Seconds since 1970 as Windows counts. The years are those that a certificate can name.
::FILETIME filetime_of(der::seconds now) noexcept {
  constexpr der::seconds year_10000 = 253'402'300'800;
  const auto at =
      static_cast<std::uint64_t>(std::clamp<der::seconds>(now, 0, year_10000) + from_1601_to_1970) *
      10'000'000;
  return {static_cast<::DWORD>(at), static_cast<::DWORD>(at >> 32)};
}

// The certificate at the end of `found` when Windows has nothing at all against it.
::PCCERT_CONTEXT faultless_end(const ::CERT_CHAIN_CONTEXT& found) noexcept {
  if (found.TrustStatus.dwErrorStatus != CERT_TRUST_NO_ERROR || found.cChain != 1)
    return nullptr;
  const ::CERT_SIMPLE_CHAIN& chain = *found.rgpChain[0];
  if (chain.TrustStatus.dwErrorStatus != CERT_TRUST_NO_ERROR || chain.cElement == 0)
    return nullptr;
  const ::CERT_CHAIN_ELEMENT& end = *chain.rgpElement[chain.cElement - 1];
  if (end.TrustStatus.dwErrorStatus != CERT_TRUST_NO_ERROR ||
      (end.TrustStatus.dwInfoStatus & CERT_TRUST_IS_SELF_SIGNED) == 0)
    return nullptr;
  return end.pCertContext;
}

} // namespace

std::vector<std::byte> windows_trust::authority_for(std::span<const bytes> sent,
                                                    der::seconds now) const noexcept {
  if (sent.empty())
    return {};
  // What the server sent lies in a store of its own, in memory and for this call only.
  const store beside(
      ::CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, CERT_STORE_CREATE_NEW_FLAG, nullptr));
  const ::PCCERT_CONTEXT own = context_of(sent[0]);
  std::vector<std::byte> authority;
  if (beside.get() != nullptr && own != nullptr) {
    for (const bytes der : sent.subspan(1)) // one that Windows does not read is not there
      (void)::CertAddEncodedCertificateToStore(
          beside.get(), X509_ASN_ENCODING, reinterpret_cast<const ::BYTE*>(der.data()),
          static_cast<::DWORD>(der.size()), CERT_STORE_ADD_ALWAYS, nullptr);
    char for_servers_only[] = szOID_PKIX_KP_SERVER_AUTH;
    char* uses[] = {for_servers_only};
    ::CERT_CHAIN_PARA wanted{};
    wanted.cbSize = sizeof wanted;
    wanted.RequestedUsage = {USAGE_MATCH_TYPE_AND, {1, uses}};
    ::FILETIME at = filetime_of(now);
    // Both keep Windows from the network: this is on the thread of whoever connects. On a
    // network where nobody answered it took 27 to 65 ms and sent nothing; without the two it
    // took 12 s, and sent questions to the name server.
    constexpr ::DWORD only_here = CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL | CERT_CHAIN_DISABLE_AIA;
    ::PCCERT_CHAIN_CONTEXT found = nullptr;
    if (ask_.get(ask_.engine, own, &at, beside.get(), &wanted, only_here, nullptr, &found) != 0) {
      const ::PCCERT_CONTEXT end = faultless_end(*found);
      try {
        if (end != nullptr && is_anchor(end, untrusted_))
          authority.assign(der_of(end).begin(), der_of(end).end());
      } catch (const std::bad_alloc&) {
        authority.clear(); // no memory, no authority
      }
      ask_.free(found);
    }
  }
  if (own != nullptr)
    ::CertFreeCertificateContext(own);
  return authority;
}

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
  bool found = is_in(untrusted_.get(), CERT_FIND_EXISTING, cert);
  for (const ::DWORD kind :
       {::DWORD{CERT_SUBJECT_PUBLIC_KEY_MD5_HASH_PROP_ID}, ::DWORD{CERT_SIGNATURE_HASH_PROP_ID}}) {
    std::byte room[64];
    ::DWORD size = sizeof room;
    if (::CertGetCertificateContextProperty(cert, kind, room, &size) != 0) {
      for (const distrust_list& list : lists_)
        found = found || list.names(std::span(room).first(size));
      // An ECDSA signature has a second form that anybody can compute, and which is as good.
      // So the store is searched by what is signed too, not only for the same bytes.
      const ::CRYPT_HASH_BLOB hash{size, reinterpret_cast<::BYTE*>(room)};
      if (kind == CERT_SIGNATURE_HASH_PROP_ID)
        found = found || is_in(untrusted_.get(), CERT_FIND_SIGNATURE_HASH, &hash);
    } else if (kind != CERT_SIGNATURE_HASH_PROP_ID || !has_no_hash(::GetLastError())) {
      found = true;
    }
  }
  ::CertFreeCertificateContext(cert);
  return found;
}

certificate_list anchors_of(::HCERTSTORE trusted, const distrusted& untrusted) {
  certificate_list found;
  for (walk each(trusted); each.next();) {
    const bytes der = der_of(each.at);
    const der::seconds until = listed_until(trusted, each.at, untrusted);
    if (until == never)
      continue;
    if (found.size() == max_pem_certificates)
      raise<out_of_space>(anchors_error::too_large);
    if (!(until == whenever ? found.add(der) : found.add(der, until)))
      found.leave_one_out();
  }
  if (found.size() == 0)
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
  auto system = std::make_unique<const windows::windows_trust>(windows::distrusted(
      untrusted.get(),
      windows::read_registry(HKEY_LOCAL_MACHINE, CERT_AUTO_UPDATE_LOCAL_MACHINE_REGPATH,
                             CERT_DISALLOWED_CERT_AUTO_UPDATE_ENCODED_CTL_VALUE_NAME)));
  certificate_list found = windows::anchors_of(trusted.get(), system->untrusted());
  found.keep(std::move(system));
  return found;
}

} // namespace vtr::x509

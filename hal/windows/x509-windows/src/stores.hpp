// What system_anchors does with two certificate stores and a list, apart from which ones they
// are: the tests fill stores and write lists of their own.
#pragma once

#include <cstddef>
#include <span>
#include <utility>
#include <vector>
#include <vtr/x509/distrust_list.hpp>
#include <vtr/x509/system_anchors.hpp>
#include <vtr/x509/system_trust.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <wincrypt.h>

namespace vtr::x509::windows {

// Closes its store.
class store {
public:
  explicit store(::HCERTSTORE handle) noexcept : handle_(handle) {}
  store(store&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
  store& operator=(store&&) = delete;
  ~store() {
    if (handle_ != nullptr)
      ::CertCloseStore(handle_, 0);
  }
  [[nodiscard]] ::HCERTSTORE get() const noexcept { return handle_; }

private:
  ::HCERTSTORE handle_;
};

// What this Windows refuses whoever signed it: the certificates of a store, also with another
// signature that is as good, and what the lists name that are in the store or beside it. As
// they were when it was made.
class distrusted {
public:
  // `untrusted` may be closed afterwards. `list` is what the registry holds, empty for none.
  // Throws: io_failure (distrusted_unreadable, distrusted_unknown), and std::bad_alloc.
  distrusted(::HCERTSTORE untrusted, std::vector<std::byte> list);

  // Whether a certificate in DER is one of them. True for one that Windows cannot read.
  [[nodiscard]] bool names(bytes der) const noexcept;

private:
  void add(std::vector<std::byte> list);

  store untrusted_;
  std::vector<std::vector<std::byte>> owned_; // what `lists_` looks into
  std::vector<distrust_list> lists_;
};

// Whom to ask for a chain: Windows' two functions, and the engine that they are asked with. The
// tests put others in their place: the machine's own engine (null) may add an authority to the
// machine's list.
struct chain_asker {
  ::HCERTCHAINENGINE engine = nullptr;
  decltype(&::CertGetCertificateChain) get = &::CertGetCertificateChain;
  decltype(&::CertFreeCertificateChain) free = &::CertFreeCertificateChain;
};

// What a list of this Windows keeps.
class windows_trust final : public system_trust {
public:
  explicit windows_trust(distrusted untrusted, chain_asker ask = {}) noexcept
      : untrusted_(std::move(untrusted)), ask_(ask) {}
  [[nodiscard]] const distrusted& untrusted() const noexcept { return untrusted_; }

  [[nodiscard]] bool distrusts(const certificate& cert) const noexcept override {
    return untrusted_.names(cert.der);
  }
  // The end of the one chain that Windows finds without any fault and without a network, unless
  // `untrusted` names that end, it is not for servers or its trust has ended. Windows itself
  // has then heeded the names and the date that it knows for this authority.
  [[nodiscard]] std::vector<std::byte> authority_for(std::span<const bytes> sent,
                                                     der::seconds now) const noexcept override;

private:
  distrusted untrusted_;
  chain_asker ask_;
};

// The bytes of a value in the registry, empty when there is no such key or value. Throws:
// io_failure (distrusted_unreadable), also for a value of another type.
[[nodiscard]] std::vector<std::byte> read_registry(::HKEY root, const wchar_t* key,
                                                   const wchar_t* value);

// The certificates of `trusted` that are for servers and that `untrusted` does not name, each
// with the date that Windows has beside it; without those whose trust has ended or is for some
// names only. The README has the table. Throws as system_anchors does, but for `unreadable`.
[[nodiscard]] certificate_list anchors_of(::HCERTSTORE trusted, const distrusted& untrusted);

} // namespace vtr::x509::windows

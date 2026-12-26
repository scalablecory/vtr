// What system_anchors does with two certificate stores and a list, apart from which ones they
// are: the tests fill stores and write lists of their own.
#pragma once

#include <cstddef>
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
  store(const store&) = delete;
  store& operator=(const store&) = delete;
  ~store() {
    if (handle_ != nullptr)
      ::CertCloseStore(handle_, 0);
  }
  [[nodiscard]] ::HCERTSTORE get() const noexcept { return handle_; }

private:
  const ::HCERTSTORE handle_;
};

// What this Windows refuses whoever signed it: the certificates of a store, and what the lists
// name that are in the store or beside it. As they were when it was made.
class distrusted final : public system_trust {
public:
  // `untrusted` may be closed afterwards. `list` is what the registry holds, empty for none.
  // Throws: io_failure (distrusted_unreadable, distrusted_unknown), and std::bad_alloc.
  distrusted(::HCERTSTORE untrusted, std::vector<std::byte> list);

  [[nodiscard]] bool distrusts(const certificate& cert) const noexcept override {
    return names(cert.der);
  }
  // The same for a certificate in DER. True for one that Windows cannot read.
  [[nodiscard]] bool names(bytes der) const noexcept;

private:
  void add(std::vector<std::byte> list);

  store untrusted_;
  std::vector<std::vector<std::byte>> owned_; // what `lists_` looks into
  std::vector<distrust_list> lists_;
};

// The bytes of a value in the registry, empty when there is no such key or value. Throws:
// io_failure (distrusted_unreadable), also for a value of another type.
[[nodiscard]] std::vector<std::byte> read_registry(::HKEY root, const wchar_t* key,
                                                   const wchar_t* value);

// The certificates of `trusted` that are for servers and that `untrusted` does not name.
// Throws as system_anchors does, but for `unreadable`.
[[nodiscard]] certificate_list anchors_of(::HCERTSTORE trusted, const distrusted& untrusted);

} // namespace vtr::x509::windows

// What system_anchors does with two certificate stores, apart from which ones they are: the
// tests fill stores of their own.
#pragma once

#include <vtr/x509/system_anchors.hpp>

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

// The certificates of `trusted` that are for servers and not in `untrusted`. Throws as
// system_anchors does, but for `unreadable`.
[[nodiscard]] certificate_list anchors_of(::HCERTSTORE trusted, ::HCERTSTORE untrusted);

} // namespace vtr::x509::windows

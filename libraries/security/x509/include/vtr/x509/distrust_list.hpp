// The list of distrusted certificates that Windows fetches from Microsoft and keeps: a
// certificate trust list (CTL) in a PKCS #7 envelope. x509-windows reads it out of the
// registry. This header knows the bytes and asks no system.
//
// An entry is a hash. Windows' header wincrypt.h names the two kinds, and only their length
// tells them apart: 16 bytes are the MD5 of a certificate's public key (the bits of its
// subjectPublicKey), which refuses every certificate with that key; 20, 32, 48 and 64 bytes
// are the hash of its TBSCertificate, by the algorithm that its signature uses.
//
// The envelope's signature is not checked: Windows did that before it stored the list, and
// who can write there can write the list of authorities too.
#pragma once

#include <cstddef>
#include <vtr/x509/der.hpp>
#include <vtr/x509/error.hpp>

namespace vtr::x509 {

// A list that was read, as views into its bytes, which must outlive it. Without any it names
// nothing.
class distrust_list {
public:
  distrust_list() = default;

  // Reads the whole list. `unsupported_list` for one of another kind, for an entry with a hash
  // of any other length, and for a critical extension: never a list with a part passed over.
  // The other errors are of the encoding.
  [[nodiscard]] static result<distrust_list> parse(der::bytes list);

  // Whether an entry is exactly `hash`. Looks at each.
  [[nodiscard]] bool names(der::bytes hash) const noexcept;
  [[nodiscard]] std::size_t size() const noexcept { return size_; }

private:
  der::bytes entries_; // the content of trustedSubjects, checked
  std::size_t size_ = 0;
};

} // namespace vtr::x509

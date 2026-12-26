// The one certificate that a server must show, for a server that made its own
// (vtr/tls/connect.hpp, `exactly`).
#pragma once

#include <cstddef>
#include <optional>
#include <span>

namespace vtr::tls {

// The bytes of one certificate in DER, which live until the call has ended. The server has to
// show these bytes, all of them, and to have the key. The dates in it count. Its name does not:
// one who has the key is who was meant, by whatever name or address it was reached. Nobody
// vouches for it, so get the bytes from the server's owner, or compare the fingerprint with
// theirs. Bytes that are none, as of a file that is empty, are no certificate's: then every
// server is refused.
class exact_certificate {
public:
  exact_certificate() noexcept = default;
  exact_certificate(std::span<const std::byte> der) noexcept : given_(der) {}
  [[nodiscard]] const std::optional<std::span<const std::byte>>& given() const noexcept {
    return given_;
  }

private:
  std::optional<std::span<const std::byte>> given_;
};

} // namespace vtr::tls

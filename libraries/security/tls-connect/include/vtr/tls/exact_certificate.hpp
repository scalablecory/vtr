// The one certificate that a server must show, for a server that made its own
// (vtr/tls/connect.hpp, `exactly`).
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/tls/connect_error.hpp>

namespace vtr::tls {

// One certificate, named by its bytes in DER or by its fingerprint. The server has to show that
// one, and to have the key. The dates in it count. Its name does not: one who has the key is who
// was meant, by whatever name or address it was reached. Nobody vouches for it, so get either
// from the server's owner.
//
// What is kept and compared is the SHA-256 of all its bytes, so nothing that was given is
// referred to afterwards. The fingerprint is as strict as the bytes: nobody can make a second
// certificate with the same one. Bytes that are none, as of a file that is empty, are no
// certificate's: then every server is refused.
class exact_certificate {
public:
  using digest = std::array<std::byte, 32>;

  exact_certificate() noexcept = default;
  exact_certificate(std::span<const std::byte> der) noexcept : of_(crypto::sha256::hash(der)) {}
  // The fingerprint as web::serve prints it and browsers show it: 32 pairs of hexadecimal digits
  // with colons between them, with "SHA-256 " in front or without. Throws: invalid_argument
  // (connect_error::bad_fingerprint) for any other text, also one that is cut short.
  template <std::convertible_to<std::string_view> Text>
  exact_certificate(const Text& fingerprint) : of_(read(fingerprint)) {}

  // Of the certificate; empty when none was named.
  [[nodiscard]] const std::optional<digest>& given() const noexcept { return of_; }

private:
  static int value_of(char digit) noexcept {
    return digit >= '0' && digit <= '9'   ? digit - '0'
           : digit >= 'A' && digit <= 'F' ? digit - 'A' + 10
           : digit >= 'a' && digit <= 'f' ? digit - 'a' + 10
                                          : -1;
  }
  static digest read(std::string_view text) {
    constexpr std::string_view kind = "SHA-256 ";
    if (text.starts_with(kind))
      text.remove_prefix(kind.size());
    digest out{};
    bool good = text.size() == 3 * out.size() - 1;
    for (std::size_t i = 0; good && i < out.size(); ++i) {
      const int high = value_of(text[3 * i]), low = value_of(text[3 * i + 1]);
      good = high >= 0 && low >= 0 && (i + 1 == out.size() || text[3 * i + 2] == ':');
      out[i] = static_cast<std::byte>(good ? high * 16 + low : 0);
    }
    if (!good)
      raise<invalid_argument>(connect_error::bad_fingerprint);
    return out;
  }
  std::optional<digest> of_;
};

} // namespace vtr::tls

// A server's private key as it lies on a disk: PEM (RFC 7468) of PKCS #8 (RFC 5958, "PRIVATE KEY")
// or of SEC 1 (RFC 5915, "EC PRIVATE KEY"), as openssl, certbot and other ACME clients write it.
// Only a key on the curve P-256 is read. Every other text is told apart, with the line, so that
// a person hears what to do: a key of another kind, a locked one, a certificate in its place.
//
// Read: the first private key of the text. Certificates, parameters and text before it are
// passed over, so a file may have both. Lines may end in LF, CRLF or CR, and may be indented.
//
// The key is written to the caller's bytes alone: what this decodes it in is erased. The text is
// the caller's, to erase too.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

namespace vtr::x509 {

// What a text is, or lacks, that gives no key.
enum class key_refusal : std::uint8_t {
  no_key,      // no block of a private key, and none of those below
  binary,      // DER
  utf16,       // a text of two bytes a character
  certificate, // these three: the block that is there in place of a key
  request,     // for a certificate
  public_key,
  locked, // with a password
  rsa,    // these two: a private key of another kind than P-256
  other_kind,
  cut_off, // a beginning without its end
  damaged, // a character that does not belong there, or bytes that are no key
};

// A refused text: the reason, and where to look.
struct key_error {
  key_refusal why;
  std::size_t line = 1; // counted from 1; the block's first when no single line is wrong

  bool operator==(const key_error&) const = default;
};

// A sentence for whoever gave the file. It has nothing of the key in it.
[[nodiscard]] std::string_view describe(const key_error& refusal) noexcept;

// Puts the private key of `text` into `out`: the scalar, big-endian. An error leaves `out` as it
// was. Whether the number is a key of the curve is not asked: crypto::ecdsa_p256_sha256::is_key.
[[nodiscard]] std::expected<void, key_error> read_p256_key(std::string_view text,
                                                           std::span<std::byte, 32> out) noexcept;

} // namespace vtr::x509

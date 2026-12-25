// A certificate that a device makes for itself, and the number by which people know it again
// (decision 0242 item 11).
//
//   const auto key = x509_crypto::own_certificate::key::generate(chance); // once: keep both
//   const x509_crypto::own_certificate mine("heating.local", key, chance);
//   show(x509_crypto::fingerprint(mine.der()).view());
//
// No authority has signed it, so nobody believes it by itself: whoever sees it first compares
// the fingerprint by another way, on a display or over the phone, and keeps it. The profile
// is that of x509::issue: P-256, for a server, and good from 2026 without an end.
#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/error.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/x509/issue.hpp>

namespace vtr::x509_crypto {

// The certificate, inside the object. A copy is the same certificate.
class own_certificate {
public:
  // The private key; whoever has it is the device.
  using key = crypto::ecdsa_p256_sha256::key;
  static constexpr std::size_t max_name = 64;

  // For the one DNS name `name`, signed with `with`. Another call makes another certificate,
  // with another fingerprint, also for the same key. A source that repeats itself does not
  // compile: the signer refuses it (random/predictable.hpp).
  // Throws: `invalid_argument` when `name` is no host name or has over `max_name` characters;
  // `io_failure` (`crypto::error::entropy_failure`) when `chance` cannot deliver.
  template <random::entropy_source E>
  own_certificate(std::string_view name, const key& with, E& chance) {
    std::array<std::byte, 16> serial;
    if (!chance.fill(serial))
      raise<io_failure>(crypto::error::entropy_failure);
    const crypto::ecdsa_p256_sha256::signer signer(with);
    std::array<std::byte, x509::p256_spki_size> public_key;
    x509::p256_spki(signer.public_key(), public_key);
    const auto id = crypto::sha256::hash(signer.public_key());
    size_ = x509::issue(
                {.serial = serial,
                 .common_name = name,
                 .dns_name = name,
                 .ip_addresses = {},
                 .subject_key_id = std::span(id).template first<20>()},
                public_key,
                [&](std::span<const std::byte> text) { return signer.sign(chance, text); }, room_)
                .size();
  }

  // As TLS sends it. To keep and to show: it is no secret.
  [[nodiscard]] std::span<const std::byte> der() const noexcept {
    return std::span(room_).first(size_);
  }

private:
  std::array<std::byte, x509::leaf_bound(max_name, 0, max_name)> room_{};
  std::size_t size_ = 0;
};

// The SHA-256 of a certificate in DER, as browsers and `openssl x509 -fingerprint -sha256`
// show it: 32 pairs of digits in upper case with colons between them.
class fingerprint {
public:
  explicit fingerprint(std::span<const std::byte> der) noexcept {
    constexpr std::string_view digits = "0123456789ABCDEF";
    char* at = text_.data();
    for (const std::byte b : crypto::sha256::hash(der)) {
      if (at != text_.data())
        *at++ = ':';
      *at++ = digits[std::to_integer<unsigned>(b) >> 4];
      *at++ = digits[std::to_integer<unsigned>(b) & 15];
    }
  }
  [[nodiscard]] std::string_view view() const noexcept { return {text_.data(), text_.size()}; }
  bool operator==(const fingerprint&) const = default;

private:
  std::array<char, 95> text_;
};

} // namespace vtr::x509_crypto

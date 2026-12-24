// A key and a certificate that a device makes for itself.
#pragma once

#include "system_entropy.hpp" // the system's random bytes: crypto's guide shows it
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/x509/issue.hpp>

// guide: make
namespace crypto = vtr::crypto;
namespace x509 = vtr::x509;
using signer = crypto::ecdsa_p256_sha256::signer; // holds the private key

// The certificate for `key`, for the one DNS name. Empty: no random bytes. Throws
// `vtr::invalid_argument` for what is no host name, and for one of more than 64 characters.
std::vector<std::byte> own_certificate(const signer& key, crypto::hmac_drbg& chance,
                                       std::string_view name) {
  std::array<std::byte, 16> serial;
  if (!chance.generate(serial))
    return {};
  std::array<std::byte, x509::p256_spki_size> public_key;
  x509::p256_spki(key.public_key(), public_key);
  const auto id = crypto::sha256::hash(key.public_key());

  std::vector<std::byte> out(x509::leaf_bound(name.size(), 0, name.size()));
  bool is_signed = true;
  const auto written = x509::issue(
      {.serial = serial,
       .common_name = name,
       .dns_name = name,
       .ip_addresses = {},
       .subject_key_id = std::span(id).first<20>()},
      public_key,
      [&](std::span<const std::byte> text) {
        const auto signature = key.sign(chance, text);
        is_signed = signature.has_value();
        return signature.value_or(signer::signature{});
      },
      out);
  out.resize(is_signed ? written.size() : 0);
  return out;
}
// guide: end

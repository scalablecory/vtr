// The bodies of <vtr/web_host/self_signed.hpp>.
#pragma once

namespace vtr::web_host {

inline void write_pin(std::span<const std::byte, 32> digest,
                      std::span<char, self_signed::pin_text_size> out) noexcept {
  static constexpr char alphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  constexpr std::string_view prefix = "sha256//";
  std::memcpy(out.data(), prefix.data(), prefix.size());
  std::size_t at = prefix.size();
  for (std::size_t i = 0; i < digest.size(); i += 3) {
    const std::size_t left = digest.size() - i;
    std::uint32_t group = std::to_integer<std::uint32_t>(digest[i]) << 16;
    if (left > 1)
      group |= std::to_integer<std::uint32_t>(digest[i + 1]) << 8;
    if (left > 2)
      group |= std::to_integer<std::uint32_t>(digest[i + 2]);
    out[at++] = alphabet[(group >> 18) & 63];
    out[at++] = alphabet[(group >> 12) & 63];
    out[at++] = left > 1 ? alphabet[(group >> 6) & 63] : '=';
    out[at++] = left > 2 ? alphabet[group & 63] : '=';
  }
}

inline void write_fingerprint(std::span<const std::byte, 32> digest,
                              std::span<char, self_signed::fingerprint_text_size> out) noexcept {
  static constexpr char hex[] = "0123456789ABCDEF";
  std::size_t at = 0;
  for (std::size_t i = 0; i < digest.size(); ++i) {
    if (i != 0)
      out[at++] = ':';
    const auto octet = std::to_integer<unsigned>(digest[i]);
    out[at++] = hex[octet >> 4];
    out[at++] = hex[octet & 15];
  }
}

inline crypto::ecdsa_p256_sha256::signer self_signed::make_key(crypto::hmac_drbg& drbg,
                                                               crypto::secret<32>& out) noexcept {
  // A scalar uniform in [1, n-1] by rejection (FIPS 186-5 A.2.2): from_private refuses 0
  // and n or more, which a random 256-bit string is with probability about 2^-32.
  for (;;) {
    if (!drbg.generate(out.view()))
      vtr::panic("https: no randomness for the self-signed key (the entropy source failed)");
    if (auto key = crypto::ecdsa_p256_sha256::signer::from_private(out.view()))
      return std::move(*key);
  }
}

inline self_signed::self_signed(random::entropy_ref entropy, const char* label) noexcept
    : drbg_(drbg_or_panic(entropy)), signer_(make_key(drbg_, key_)) {
  x509::p256_spki(signer_.public_key(), spki_);
  // RFC 7093 2 method 1: the leftmost 160 bits of the SHA-256 of the subjectPublicKey BIT
  // STRING's value (the uncompressed point).
  const auto point_hash = crypto::sha256::hash(signer_.public_key());
  std::memcpy(key_id_.data(), point_hash.data(), key_id_.size());
  write_pin(crypto::sha256::hash(spki_), pin_);
  if (label != nullptr)
    set_label(label);
  issue({});
}

inline void self_signed::set_label(std::string_view name) noexcept {
  if (name.empty() || name.size() > max_label)
    vtr::panic("https: the mDNS label is empty or longer than 63 octets");
  std::memcpy(label_.data(), name.data(), name.size());
  std::memcpy(dns_name_.data(), name.data(), name.size());
  std::memcpy(dns_name_.data() + name.size(), suffix.data(), suffix.size());
  label_size_ = name.size();
}

inline bool self_signed::rename(const char* label) noexcept {
  const std::string_view name(label);
  if (name == std::string_view(label_.data(), label_size_))
    return false;
  set_label(name);
  return true;
}

inline void self_signed::issue(std::span<const io::ipv4_address> addresses,
                               std::span<const io::ipv6_address> addresses6) noexcept {
  std::array<std::array<std::byte, 16>, max_addresses> octets{};
  std::array<std::span<const std::byte>, max_addresses> named{};
  std::size_t count = 0;
  for (const io::ipv4_address a : addresses) {
    if (count == max_addresses)
      break;
    if (a.is_any())
      continue;
    for (int i = 0; i < 4; ++i)
      octets[count][static_cast<std::size_t>(i)] = std::byte{a.octet(i)};
    named[count] = std::span(octets[count]).first(4);
    ++count;
  }
  for (const io::ipv6_address& a : addresses6) {
    if (count == max_addresses)
      break;
    if (a == io::ipv6_address{})
      continue;
    std::memcpy(octets[count].data(), a.bytes.data(), 16);
    named[count] = octets[count];
    ++count;
  }
  std::array<std::byte, 16> serial{};
  if (!drbg_.generate(serial))
    vtr::panic("https: no randomness for the certificate's serial");
  serial[0] |= std::byte{0x01}; // never zero once issue() clears the top bit
  const bool named_host = label_size_ != 0;
  const x509::leaf_profile profile{
      .serial = serial,
      .common_name = named_host ? std::string_view(label_.data(), label_size_) : "vtr",
      .dns_name = named_host ? std::string_view(dns_name_.data(), label_size_ + suffix.size())
                             : std::string_view(),
      .ip_addresses = std::span(named.data(), count),
      .subject_key_id = key_id_};
  auto& out = buffers_[issued_ % 2];
  std::span<const std::byte> written;
  // The profile is the host's own (a label checked above, addresses of four octets), so a
  // refusal is a broken invariant: a panic, not a failure the host could handle.
  try {
    written = x509::issue(
        profile, spki_,
        [this](std::span<const std::byte> tbs) {
          auto signature = signer_.sign(drbg_, tbs);
          if (!signature)
            vtr::panic("https: signing the self-signed certificate failed");
          return *signature;
        },
        out);
  } catch (const vtr::failure&) {
    vtr::panic("https: the self-signed certificate's profile was refused (the mDNS label?)");
  }
  chain_[0] = written;
  ++issued_;
  write_fingerprint(crypto::sha256::hash(written), fingerprint_);
}

} // namespace vtr::web_host

namespace vtr::web {

inline std::string_view tls_identity::fingerprint() const noexcept {
  return source != nullptr ? source->fingerprint() : std::string_view();
}
inline std::string_view tls_identity::pin() const noexcept {
  return source != nullptr ? source->pin() : std::string_view();
}

inline std::string_view tls_identity_page(const tls_identity& identity,
                                          alloc::arena_handle& scratch) {
  constexpr std::string_view sha = "sha256 ", pin = "\npin ", end = "\n";
  const std::string_view parts[] = {sha, identity.fingerprint(), pin, identity.pin(), end};
  std::size_t size = 0;
  for (const std::string_view part : parts)
    size += part.size();
  auto* out = static_cast<char*>(scratch.allocate(size, 1));
  if (out == nullptr)
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
  std::size_t at = 0;
  for (const std::string_view part : parts) {
    if (part.empty())
      continue; // an empty view's data() may be null, which memcpy may not take
    std::memcpy(out + at, part.data(), part.size());
    at += part.size();
  }
  return {out, size};
}

} // namespace vtr::web

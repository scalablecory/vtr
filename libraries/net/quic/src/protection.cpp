// Packet protection (RFC 9001 5 and 6): key derivation, AEAD, header protection, Initial
// secrets and the Retry integrity tag.
#include <algorithm>
#include <cstring>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/quic/protection.hpp>
#include <vtr/tls/key_schedule.hpp>

namespace vtr::quic {

namespace {

constexpr std::byte initial_salt[20] = {
    std::byte{0x38}, std::byte{0x76}, std::byte{0x2c}, std::byte{0xf7}, std::byte{0xf5},
    std::byte{0x59}, std::byte{0x34}, std::byte{0xb3}, std::byte{0x4d}, std::byte{0x17},
    std::byte{0x9a}, std::byte{0xe6}, std::byte{0xa4}, std::byte{0xc8}, std::byte{0x0c},
    std::byte{0xad}, std::byte{0xcc}, std::byte{0xbb}, std::byte{0x7f}, std::byte{0x0a}};
constexpr std::byte retry_key[16] = {
    std::byte{0xbe}, std::byte{0x0c}, std::byte{0x69}, std::byte{0x0b},
    std::byte{0x9f}, std::byte{0x66}, std::byte{0x57}, std::byte{0x5a},
    std::byte{0x1d}, std::byte{0x76}, std::byte{0x6b}, std::byte{0x54},
    std::byte{0xe3}, std::byte{0x68}, std::byte{0xc8}, std::byte{0x4e}};
constexpr std::byte retry_nonce[12] = {std::byte{0x46}, std::byte{0x15}, std::byte{0x99},
                                       std::byte{0xd3}, std::byte{0x5d}, std::byte{0x63},
                                       std::byte{0x2b}, std::byte{0xf2}, std::byte{0x23},
                                       std::byte{0x98}, std::byte{0x25}, std::byte{0xbb}};

constexpr std::size_t key_size(cipher_suite s) noexcept {
  return s == cipher_suite::aes128_gcm_sha256 ? 16 : 32;
}

} // namespace

bool expand_label(cipher_suite s, std::span<const std::byte> secret, const char* label,
                  std::span<std::byte> out) noexcept {
  if (s == cipher_suite::aes256_gcm_sha384)
    return tls::hkdf_expand_label<crypto::sha384>(secret, label, {}, out);
  return tls::hkdf_expand_label<crypto::sha256>(secret, label, {}, out);
}

packet_key::packet_key(packet_key&& o) noexcept { *this = std::move(o); }

packet_key& packet_key::operator=(packet_key&& o) noexcept {
  if (this == &o)
    return *this;
  clear();
  aead_ = o.aead_;
  suite_ = o.suite_;
  features_ = o.features_;
  iv_ = o.iv_;
  secret_ = o.secret_;
  secret_len_ = o.secret_len_;
  hp_aes_ = o.hp_aes_;
  hp_chacha_ = o.hp_chacha_;
  o.clear();
  return *this;
}

void packet_key::clear() noexcept {
  aead_.emplace<0>(); // the AEAD types wipe their keys when they die
  crypto::wipe(iv_);
  crypto::wipe(secret_);
  secret_len_ = 0;
  crypto::wipe_object(hp_aes_);
  crypto::wipe(hp_chacha_);
}

void packet_key::derive(cipher_suite s, std::span<const std::byte> secret, bool with_hp,
                        crypto::cpu_features f) noexcept {
  std::array<std::byte, 32> key{};
  const std::size_t ks = key_size(s);
  (void)expand_label(s, secret, "quic key", std::span(key.data(), ks));
  (void)expand_label(s, secret, "quic iv", iv_);
  switch (s) {
  case cipher_suite::aes128_gcm_sha256:
    aead_.emplace<crypto::aes128_gcm>(std::span<const std::byte, 16>(key.data(), 16), f);
    break;
  case cipher_suite::aes256_gcm_sha384:
    aead_.emplace<crypto::aes256_gcm>(std::span<const std::byte, 32>(key.data(), 32), f);
    break;
  case cipher_suite::chacha20_poly1305_sha256:
    aead_.emplace<crypto::chacha20_poly1305>(std::span<const std::byte, 32>(key.data(), 32));
    break;
  }
  if (with_hp) {
    (void)expand_label(s, secret, "quic hp", std::span(key.data(), ks));
    if (s == cipher_suite::chacha20_poly1305_sha256)
      std::copy_n(key.begin(), 32, hp_chacha_.begin());
    else
      crypto::detail::gcm_init(hp_aes_, std::span<const std::byte>(key.data(), ks), f);
  }
  crypto::wipe(key);
  suite_ = s;
  features_ = f;
  std::copy(secret.begin(), secret.end(), secret_.begin());
  secret_len_ = static_cast<std::uint8_t>(secret.size());
}

bool packet_key::install(cipher_suite s, std::span<const std::byte> secret,
                         crypto::cpu_features f) noexcept {
  if (secret.size() != secret_size(s))
    return false;
  clear();
  derive(s, secret, true, f);
  return true;
}

bool packet_key::next(packet_key& out) const noexcept {
  if (!valid())
    return false;
  std::array<std::byte, max_secret_size> ns{};
  const auto n = secret();
  (void)expand_label(suite_, n, "quic ku", std::span(ns.data(), n.size()));
  out.clear();
  out.derive(suite_, std::span<const std::byte>(ns.data(), n.size()), false, features_);
  out.hp_aes_ = hp_aes_;
  out.hp_chacha_ = hp_chacha_;
  crypto::wipe(ns);
  return true;
}

std::array<std::byte, 12> packet_key::nonce(std::uint64_t pn) const noexcept {
  std::array<std::byte, 12> n = iv_;
  for (std::size_t i = 0; i < 8; ++i)
    n[11 - i] ^= static_cast<std::byte>(pn >> (8 * i));
  return n;
}

bool packet_key::seal(std::uint64_t pn, std::span<const std::byte> header,
                      std::span<const std::byte> plaintext,
                      std::span<std::byte> out) const noexcept {
  const auto n = nonce(pn);
  // get_if, not std::visit: visit can throw bad_variant_access, which freestanding lacks.
  if (const auto* a = std::get_if<crypto::aes128_gcm>(&aead_))
    return a->seal(n, header, plaintext, out);
  if (const auto* a = std::get_if<crypto::aes256_gcm>(&aead_))
    return a->seal(n, header, plaintext, out);
  if (const auto* a = std::get_if<crypto::chacha20_poly1305>(&aead_))
    return a->seal(n, header, plaintext, out);
  return false;
}

bool packet_key::open(std::uint64_t pn, std::span<const std::byte> header,
                      std::span<const std::byte> sealed, std::span<std::byte> out) const noexcept {
  const auto n = nonce(pn);
  if (const auto* a = std::get_if<crypto::aes128_gcm>(&aead_))
    return a->open(n, header, sealed, out);
  if (const auto* a = std::get_if<crypto::aes256_gcm>(&aead_))
    return a->open(n, header, sealed, out);
  if (const auto* a = std::get_if<crypto::chacha20_poly1305>(&aead_))
    return a->open(n, header, sealed, out);
  return false;
}

std::array<std::byte, 5>
packet_key::mask(std::span<const std::byte, hp_sample_size> sample) const noexcept {
  std::array<std::byte, 5> m{};
  if (suite_ == cipher_suite::chacha20_poly1305_sha256) {
    // RFC 9001 5.4.4: counter = sample[0..4] little-endian, nonce = sample[4..16].
    const std::uint32_t counter = crypto::load_le32(sample.data());
    std::array<std::byte, 64> block{};
    crypto::chacha20_block(hp_chacha_, std::span<const std::byte, 12>(sample.data() + 4, 12),
                           counter, block);
    std::copy_n(block.begin(), 5, m.begin());
    crypto::wipe(block);
  } else {
    std::byte out[16];
    crypto::detail::aes_encrypt_block(hp_aes_, sample.data(), out);
    std::copy_n(out, 5, m.begin());
  }
  return m;
}

void initial_secrets(std::span<const std::byte> dcid, std::span<std::byte, 32> client_secret,
                     std::span<std::byte, 32> server_secret) noexcept {
  auto initial = crypto::hkdf_extract<crypto::sha256>(initial_salt, dcid);
  (void)tls::hkdf_expand_label<crypto::sha256>(initial, "client in", {}, client_secret);
  (void)tls::hkdf_expand_label<crypto::sha256>(initial, "server in", {}, server_secret);
  crypto::wipe(initial);
}

void initial_keys(std::span<const std::byte> dcid, role r, packet_key& read, packet_key& write,
                  crypto::cpu_features f) noexcept {
  std::array<std::byte, 32> c{}, s{};
  initial_secrets(dcid, c, s);
  (void)(r == role::client ? write : read).install(cipher_suite::aes128_gcm_sha256, c, f);
  (void)(r == role::client ? read : write).install(cipher_suite::aes128_gcm_sha256, s, f);
  crypto::wipe(c);
  crypto::wipe(s);
}

bool retry_tag(std::span<const std::byte> odcid, std::span<const std::byte> retry,
               std::span<std::byte, 16> tag) noexcept {
  if (odcid.size() > max_cid_length || 1 + odcid.size() + retry.size() > max_retry_pseudo)
    return false;
  std::byte pseudo[max_retry_pseudo];
  std::size_t n = 0;
  pseudo[n++] = static_cast<std::byte>(odcid.size());
  std::copy(odcid.begin(), odcid.end(), pseudo + n);
  n += odcid.size();
  std::copy(retry.begin(), retry.end(), pseudo + n);
  n += retry.size();
  const crypto::aes128_gcm a(std::span<const std::byte, 16>(retry_key, 16));
  return a.seal(std::span<const std::byte, 12>(retry_nonce, 12), std::span(pseudo, n), {}, tag);
}

void apply_header_mask(std::span<std::byte> packet, std::size_t pn_offset, std::size_t pn_len,
                       std::span<const std::byte, 5> mask) noexcept {
  const bool long_header = (static_cast<std::uint8_t>(packet[0]) & 0x80) != 0;
  packet[0] ^= mask[0] & static_cast<std::byte>(long_header ? 0x0f : 0x1f);
  for (std::size_t i = 0; i < pn_len; ++i)
    packet[pn_offset + i] ^= mask[1 + i];
}

std::size_t unprotect_header(const packet_key& k, std::span<std::byte> packet,
                             std::size_t pn_offset) noexcept {
  if (packet.size() < pn_offset + 4 + hp_sample_size)
    return 0;
  const auto m =
      k.mask(std::span<const std::byte, hp_sample_size>(packet.data() + pn_offset + 4, 16));
  const bool long_header = (static_cast<std::uint8_t>(packet[0]) & 0x80) != 0;
  packet[0] ^= m[0] & static_cast<std::byte>(long_header ? 0x0f : 0x1f);
  const std::size_t pn_len = (static_cast<std::uint8_t>(packet[0]) & 0x03) + 1u;
  for (std::size_t i = 0; i < pn_len; ++i)
    packet[pn_offset + i] ^= m[1 + i];
  return pn_len;
}

bool protect_header(const packet_key& k, std::span<std::byte> packet, std::size_t pn_offset,
                    std::size_t pn_len) noexcept {
  if (packet.size() < pn_offset + 4 + hp_sample_size)
    return false;
  const auto m =
      k.mask(std::span<const std::byte, hp_sample_size>(packet.data() + pn_offset + 4, 16));
  apply_header_mask(packet, pn_offset, pn_len, m);
  return true;
}

} // namespace vtr::quic

// Packet protection (RFC 9001 5): the keys of one direction at one encryption level, the
// AEAD over a packet's payload with the header as associated data, header protection,
// the Initial secrets (5.2), the Retry integrity tag (5.8) and the key update secrets
// (6). The AEADs are TLS 1.3's three: AES-128-GCM, AES-256-GCM and ChaCha20-Poly1305;
// header protection is AES-ECB or ChaCha20 under the suite's own hp key (5.4).
//
// A packet_key wipes its secret and keys when it dies or is cleared. It keeps the traffic
// secret so the next key phase can be derived (`next`); the header protection key does
// not change across key updates (RFC 9001 6.1), so `next` carries it over.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <variant>
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/chacha20_poly1305.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/quic/types.hpp>

namespace vtr::quic {

inline constexpr std::size_t aead_tag_size = 16;
inline constexpr std::size_t hp_sample_size = 16;
inline constexpr std::size_t max_secret_size = 48; // SHA-384

// The AEAD usage limits of RFC 9001 6.6: packets protected with one key (confidentiality)
// and packets that failed authentication across the connection (integrity).
struct aead_limits {
  std::uint64_t confidentiality;
  std::uint64_t integrity;
};
constexpr aead_limits limits_of(cipher_suite s) noexcept {
  return s == cipher_suite::chacha20_poly1305_sha256
             ? aead_limits{std::uint64_t{1} << 62, std::uint64_t{1} << 36}
             : aead_limits{std::uint64_t{1} << 23, std::uint64_t{1} << 52};
}

class packet_key {
public:
  packet_key() noexcept = default;
  packet_key(const packet_key&) = delete;
  packet_key& operator=(const packet_key&) = delete;
  packet_key(packet_key&& o) noexcept;
  packet_key& operator=(packet_key&& o) noexcept;
  ~packet_key() { clear(); }

  // Derives key, IV and hp key from a traffic secret (RFC 9001 5.1). False when the
  // secret's length is not the suite's hash length.
  [[nodiscard]] bool install(cipher_suite s, std::span<const std::byte> secret,
                             crypto::cpu_features f = {}) noexcept;
  // The key of the next key phase (RFC 9001 6.1): "quic ku" from this one's secret; the
  // header protection key is kept.
  [[nodiscard]] bool next(packet_key& out) const noexcept;
  void clear() noexcept;

  [[nodiscard]] bool valid() const noexcept { return aead_.index() != 0; }
  [[nodiscard]] cipher_suite suite() const noexcept { return suite_; }
  [[nodiscard]] std::span<const std::byte> secret() const noexcept {
    return std::span<const std::byte>(secret_.data(), secret_len_);
  }
  [[nodiscard]] std::span<const std::byte, 12> iv() const noexcept { return iv_; }

  // The 12-byte nonce for packet number `pn` (5.3): the IV XORed with the left-padded pn.
  [[nodiscard]] std::array<std::byte, 12> nonce(std::uint64_t pn) const noexcept;

  // Encrypts `plaintext` (size n) into out[0..n+16): `out` may start at plaintext.data().
  [[nodiscard]] bool seal(std::uint64_t pn, std::span<const std::byte> header,
                          std::span<const std::byte> plaintext,
                          std::span<std::byte> out) const noexcept;
  // Decrypts `sealed` (ciphertext and tag) into out[0..sealed-16); false when the tag does
  // not verify (out then holds nothing usable).
  [[nodiscard]] bool open(std::uint64_t pn, std::span<const std::byte> header,
                          std::span<const std::byte> sealed,
                          std::span<std::byte> out) const noexcept;
  // The 5-byte header protection mask for a 16-byte sample (5.4.3, 5.4.4).
  [[nodiscard]] std::array<std::byte, 5>
  mask(std::span<const std::byte, hp_sample_size> sample) const noexcept;

private:
  void derive(cipher_suite s, std::span<const std::byte> secret, bool with_hp,
              crypto::cpu_features f) noexcept;

  std::variant<std::monostate, crypto::aes128_gcm, crypto::aes256_gcm,
               crypto::chacha20_poly1305>
      aead_;
  cipher_suite suite_ = cipher_suite::aes128_gcm_sha256;
  crypto::cpu_features features_{};
  std::array<std::byte, 12> iv_{};
  std::array<std::byte, max_secret_size> secret_{};
  std::uint8_t secret_len_ = 0;
  // Header protection: an AES key schedule (AES suites) or the ChaCha20 key.
  crypto::detail::gcm_key hp_aes_{};
  std::array<std::byte, 32> hp_chacha_{};
};

// The Initial secrets of RFC 9001 5.2 for the client's first Destination Connection ID:
// `client_secret` and `server_secret` receive 32 bytes each.
void initial_secrets(std::span<const std::byte> dcid, std::span<std::byte, 32> client_secret,
                     std::span<std::byte, 32> server_secret) noexcept;

// Installs the Initial keys of both directions for `r` (RFC 9001 5.2).
void initial_keys(std::span<const std::byte> dcid, role r, packet_key& read, packet_key& write,
                  crypto::cpu_features f = {}) noexcept;

// The Retry integrity tag (RFC 9001 5.8) over the Retry pseudo-packet: the original
// Destination Connection ID, then the Retry packet without its tag. False when the
// pseudo-packet is over max_retry_pseudo bytes.
inline constexpr std::size_t max_retry_pseudo = 1 + max_cid_length + 1500;
[[nodiscard]] bool retry_tag(std::span<const std::byte> odcid, std::span<const std::byte> retry,
                             std::span<std::byte, 16> tag) noexcept;

// HKDF-Expand-Label with the suite's hash (RFC 8446 7.1), for tests and the TLS double.
[[nodiscard]] bool expand_label(cipher_suite s, std::span<const std::byte> secret,
                                const char* label, std::span<std::byte> out) noexcept;
[[nodiscard]] constexpr std::size_t secret_size(cipher_suite s) noexcept {
  return s == cipher_suite::aes256_gcm_sha384 ? 48 : 32;
}

// Applies (or removes: the operation is its own inverse on the masked bits) header
// protection to a packet whose packet number starts at `pn_offset` and is `pn_len` bytes
// long. For removal, pn_len is not known before the first byte is unmasked: use
// unprotect_header.
void apply_header_mask(std::span<std::byte> packet, std::size_t pn_offset, std::size_t pn_len,
                       std::span<const std::byte, 5> mask) noexcept;
// Removes header protection: the sample starts 4 bytes after pn_offset. Returns the
// packet number length (1 to 4), 0 when the packet is too short to sample.
[[nodiscard]] std::size_t unprotect_header(const packet_key& k, std::span<std::byte> packet,
                                           std::size_t pn_offset) noexcept;
// Adds header protection to a sealed packet (pn_len known).
[[nodiscard]] bool protect_header(const packet_key& k, std::span<std::byte> packet,
                                  std::size_t pn_offset, std::size_t pn_len) noexcept;

} // namespace vtr::quic

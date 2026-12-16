// The certificate a web host makes for itself when an application asks for HTTPS without
// credentials (`web::https{}`, decision 0108 items 18 and 19): a P-256 key from the host's
// entropy, made once at start, and a self-signed leaf over it (x509::issue's profile)
// naming the host: commonName the mDNS label (or "vtr" without web::mdns), a dNSName
// `<label>.local` with web::mdns, and the host's IPv4 addresses, then with web::ipv6 its
// usable IPv6 ones (SLAAC's and the link-local), as iPAddress entries.
//
// Reissue (item 18): when the host's addresses change it calls issue() again, which writes
// the new certificate into the buffer not being served and then points the chain's one
// element at it. The TLS server's config names the chain (credentials()), an array of one
// span that never moves; a handshake reads the certificate only inside the synchronous step
// that answers a ClientHello (tls::server copies it into its output and its transcript), so
// a reissue between tasks on the host's core never changes what a handshake in flight
// reads. The key, so the SubjectPublicKeyInfo and its pin, stays for the host's life; the
// certificate's fingerprint changes with each reissue.
//
// A client pins either: the fingerprint (SHA-256 of the certificate's DER, written
// `AB:CD:...` as browsers show it), or the key (`sha256//<base64 of the SHA-256 of the
// SubjectPublicKeyInfo>`, curl's --pinnedpubkey form). The host prints both on its console
// and the application may serve them (web::tls_identity).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/secret.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/io/address.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/x509/issue.hpp>

namespace vtr::web_host {

// The host's self-signed identity (the header comment). Built once and never moved: the TLS
// server's config points into it.
class self_signed {
public:
  // The addresses (IPv4 and IPv6) a certificate names at most (more are left out).
  static constexpr std::size_t max_addresses = 4;
  // An mDNS label's longest (RFC 1035 2.3.4), so the longest commonName and, with
  // ".local", dNSName.
  static constexpr std::size_t max_label = 63;
  static constexpr std::string_view suffix = ".local";
  // One certificate's buffer: the largest leaf this profile writes.
  static constexpr std::size_t certificate_bytes =
      x509::leaf_bound(max_label + suffix.size(), max_addresses, max_label);
  static_assert(certificate_bytes + 8 <= max_chain_bytes, "the leaf must fit the first flight");
  // "AB:CD:..." and "sha256//" followed by 44 base64 characters.
  static constexpr std::size_t fingerprint_text_size = 32 * 3 - 1;
  static constexpr std::size_t pin_text_size = 8 + 44;

  // Makes the key from `entropy` (its own DRBG) and issues the first certificate, naming
  // `label` (an mDNS label, or nullptr for none: commonName "vtr", no dNSName) and no
  // address. Panics when the entropy source fails, or the label is longer than max_label
  // or is not a host name (a contract violation of the host's option).
  self_signed(random::entropy_ref entropy, const char* label) noexcept;
  self_signed(const self_signed&) = delete;
  self_signed& operator=(const self_signed&) = delete;

  // Issues a certificate naming `addresses` and then `addresses6` (web::ipv6's usable ones;
  // the first max_addresses of both; unspecified ones skipped) into the buffer not served,
  // then serves it. Call on the host's core, between tasks (the header comment).
  void issue(std::span<const io::ipv4_address> addresses,
             std::span<const io::ipv6_address> addresses6 = {}) noexcept;
  // Names `label` (the label the mDNS responder answers for now, which a conflict may have
  // changed: RFC 6762 9) from the next issue() on; true when it differs from the one named,
  // and the caller then issues again with its addresses. Panics as the constructor does.
  bool rename(const char* label) noexcept;

  // The chain (the one certificate) and the key, for the TLS server; both views live as
  // this object, and the chain's element follows each issue().
  [[nodiscard]] web::tls_credentials credentials() const noexcept {
    return web::tls_credentials(chain_, key_.view());
  }
  [[nodiscard]] std::span<const std::byte> certificate() const noexcept { return chain_[0]; }
  // The certificate's fingerprint and the key's pin, as text (the header comment).
  [[nodiscard]] std::string_view fingerprint() const noexcept {
    return {fingerprint_.data(), fingerprint_.size()};
  }
  [[nodiscard]] std::string_view pin() const noexcept { return {pin_.data(), pin_.size()}; }
  // The certificates issued so far (1 after construction).
  [[nodiscard]] unsigned issued() const noexcept { return issued_; }

private:
  static crypto::ecdsa_p256_sha256::signer make_key(crypto::hmac_drbg& drbg,
                                                    crypto::secret<32>& out) noexcept;
  // Sets label_, label_size_ and dns_name_ to `name`; panics when it is empty or too long.
  void set_label(std::string_view name) noexcept;

  crypto::hmac_drbg drbg_; // the key's, the serials' and the signatures' randomness
  crypto::secret<32> key_; // the private scalar, made by make_key
  const crypto::ecdsa_p256_sha256::signer signer_;
  std::array<std::byte, x509::p256_spki_size> spki_{};
  std::array<std::byte, 20> key_id_{}; // RFC 7093 method 1
  std::array<char, max_label> label_{};
  std::size_t label_size_ = 0; // 0: no label
  std::array<char, max_label + suffix.size()> dns_name_{};
  // Two buffers: the one served (chain_[0] names it) and the one the next issue writes.
  std::array<std::array<std::byte, certificate_bytes>, 2> buffers_{};
  std::array<std::span<const std::byte>, 1> chain_{};
  unsigned issued_ = 0; // issue() calls; its parity names the buffer served
  std::array<char, fingerprint_text_size> fingerprint_{};
  std::array<char, pin_text_size> pin_{};
};

// Writes "sha256//" and the base64 (RFC 4648 4, padded) of `digest` into `out`.
void write_pin(std::span<const std::byte, 32> digest,
               std::span<char, self_signed::pin_text_size> out) noexcept;
// Writes `digest` as uppercase hex pairs separated by ':' into `out`.
void write_fingerprint(std::span<const std::byte, 32> digest,
                       std::span<char, self_signed::fingerprint_text_size> out) noexcept;

} // namespace vtr::web_host

#include <vtr/web_host/detail/self_signed.hpp>

// The TLS 1.3 key schedule (RFC 8446 section 7), over any crypto::hash (SHA-256 for the
// AES-128-GCM and ChaCha20-Poly1305 suites, SHA-384 for AES-256-GCM).
//
// The three stages of the schedule are three types, so a secret cannot be derived out of
// order: early_secret (from the PSK, or zeros) -> handshake_secret (with the (EC)DHE
// shared secret) -> master_secret. Each derives the traffic and exporter secrets of its
// stage from a transcript hash the caller supplies (transcript<H> keeps it). Every type
// holding a secret wipes it when it dies; copies are explicit (`clone`), so a secret is
// not duplicated by accident.
//
// The free functions are the rest of section 7 and 4.6: the Finished key and verify_data
// (4.4.4; the PSK binder is the same construction, 4.2.11.2), the next application
// traffic secret of a KeyUpdate (7.2), the record key and IV (7.3) and the PSK of a
// resumption ticket (4.6.1).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/hmac.hpp>

namespace vtr::tls {

// N secret bytes, wiped when the object dies. Move-only: `clone` copies on purpose.
template <std::size_t N>
class secret_bytes {
public:
  static constexpr std::size_t size = N;
  secret_bytes() noexcept = default;
  explicit secret_bytes(std::span<const std::byte, N> b) noexcept {
    std::copy(b.begin(), b.end(), bytes_.begin());
  }
  secret_bytes(const secret_bytes&) = delete;
  secret_bytes& operator=(const secret_bytes&) = delete;
  secret_bytes(secret_bytes&& o) noexcept : bytes_(o.bytes_) { crypto::wipe(o.bytes_); }
  secret_bytes& operator=(secret_bytes&& o) noexcept {
    bytes_ = o.bytes_;
    crypto::wipe(o.bytes_);
    return *this;
  }
  ~secret_bytes() { crypto::wipe(bytes_); }

  [[nodiscard]] secret_bytes clone() const noexcept { return secret_bytes(view()); }
  [[nodiscard]] std::span<const std::byte, N> view() const noexcept { return bytes_; }
  [[nodiscard]] std::span<std::byte, N> data() noexcept { return bytes_; }

private:
  std::array<std::byte, N> bytes_{};
};

template <crypto::hash H>
using secret = secret_bytes<H::digest_size>;

// The longest label HKDF-Expand-Label takes: "tls13 " plus the label must fit a
// one-byte length.
inline constexpr std::size_t max_label = 255 - 6;

// HKDF-Expand-Label(secret, label, context, out.size()) (RFC 8446 7.1): HKDF-Expand with
// the HkdfLabel structure as info. `label` is without the "tls13 " prefix. False, with
// `out` untouched, when the label or context is longer than its one-byte length allows
// or `out` is longer than HKDF can produce.
template <crypto::hash H>
[[nodiscard]] bool hkdf_expand_label(std::span<const std::byte> secret_in, std::string_view label,
                                     std::span<const std::byte> context,
                                     std::span<std::byte> out) noexcept {
  if (label.size() > max_label || context.size() > 255 || out.size() > 255 * H::digest_size)
    return false;
  // uint16 length, opaque label<7..255>, opaque context<0..255>.
  std::byte info[2 + 1 + 255 + 1 + 255];
  std::size_t n = 0;
  info[n++] = static_cast<std::byte>(out.size() >> 8);
  info[n++] = static_cast<std::byte>(out.size());
  info[n++] = static_cast<std::byte>(6 + label.size());
  for (const char c : std::string_view("tls13 "))
    info[n++] = static_cast<std::byte>(c);
  for (const char c : label)
    info[n++] = static_cast<std::byte>(c);
  info[n++] = static_cast<std::byte>(context.size());
  std::copy(context.begin(), context.end(), info + n);
  n += context.size();
  return crypto::hkdf_expand<H>(secret_in, std::span(info, n), out);
}

// HKDF-Expand-Label to a whole secret of the hash's length.
template <crypto::hash H>
[[nodiscard]] secret<H> expand_secret(std::span<const std::byte> secret_in, std::string_view label,
                                      std::span<const std::byte> context) noexcept {
  secret<H> s;
  // The label is a literal of this file and the context at most a digest: cannot fail.
  (void)hkdf_expand_label<H>(secret_in, label, context, s.data());
  return s;
}

// Derive-Secret(secret, label, messages) with the transcript hash already computed.
template <crypto::hash H>
[[nodiscard]] secret<H> derive_secret(std::span<const std::byte> secret_in, std::string_view label,
                                      const crypto::digest_of<H>& transcript_hash) noexcept {
  return expand_secret<H>(secret_in, label, transcript_hash);
}

// Hash("") for the "derived" steps and the binder key.
template <crypto::hash H>
[[nodiscard]] crypto::digest_of<H> empty_hash() noexcept {
  return H{}.finish();
}

template <crypto::hash H>
class master_secret;
template <crypto::hash H>
class handshake_secret;

// Which kind of PSK the binder key is for (RFC 8446 7.1: "ext binder" or "res binder").
enum class psk_kind : std::uint8_t { external, resumption };

// The Early Secret: HKDF-Extract(0, PSK), with Hash.length zeros for PSK when there is
// none.
template <crypto::hash H>
class early_secret {
public:
  // `psk` empty: no PSK (a full handshake).
  explicit early_secret(std::span<const std::byte> psk = {}) noexcept {
    std::array<std::byte, H::digest_size> zeros{};
    auto d = crypto::hkdf_extract<H>({}, psk.empty() ? std::span<const std::byte>(zeros) : psk);
    secret_ = secret<H>(d);
    crypto::wipe(d);
  }

  [[nodiscard]] secret<H> binder_key(psk_kind k) const noexcept {
    return derive_secret<H>(secret_.view(), k == psk_kind::external ? "ext binder" : "res binder",
                            empty_hash<H>());
  }
  // Transcript: the ClientHello.
  [[nodiscard]] secret<H>
  client_early_traffic_secret(const crypto::digest_of<H>& transcript_hash) const noexcept {
    return derive_secret<H>(secret_.view(), "c e traffic", transcript_hash);
  }
  [[nodiscard]] secret<H>
  early_exporter_master_secret(const crypto::digest_of<H>& transcript_hash) const noexcept {
    return derive_secret<H>(secret_.view(), "e exp master", transcript_hash);
  }

  // The Handshake Secret: HKDF-Extract(Derive-Secret(., "derived", ""), (EC)DHE).
  [[nodiscard]] handshake_secret<H> handshake(std::span<const std::byte> ecdhe) const noexcept;

  [[nodiscard]] std::span<const std::byte, H::digest_size> view() const noexcept {
    return secret_.view();
  }

private:
  secret<H> secret_;
};

template <crypto::hash H>
class handshake_secret {
public:
  // Transcript: ClientHello...ServerHello.
  [[nodiscard]] secret<H>
  client_handshake_traffic_secret(const crypto::digest_of<H>& transcript_hash) const noexcept {
    return derive_secret<H>(secret_.view(), "c hs traffic", transcript_hash);
  }
  [[nodiscard]] secret<H>
  server_handshake_traffic_secret(const crypto::digest_of<H>& transcript_hash) const noexcept {
    return derive_secret<H>(secret_.view(), "s hs traffic", transcript_hash);
  }

  // The Master Secret: HKDF-Extract(Derive-Secret(., "derived", ""), 0).
  [[nodiscard]] master_secret<H> master() const noexcept;

  [[nodiscard]] std::span<const std::byte, H::digest_size> view() const noexcept {
    return secret_.view();
  }

private:
  friend class early_secret<H>;
  explicit handshake_secret(secret<H> s) noexcept : secret_(std::move(s)) {}
  secret<H> secret_;
};

template <crypto::hash H>
class master_secret {
public:
  // Transcript: ClientHello...server Finished.
  [[nodiscard]] secret<H>
  client_application_traffic_secret(const crypto::digest_of<H>& transcript_hash) const noexcept {
    return derive_secret<H>(secret_.view(), "c ap traffic", transcript_hash);
  }
  [[nodiscard]] secret<H>
  server_application_traffic_secret(const crypto::digest_of<H>& transcript_hash) const noexcept {
    return derive_secret<H>(secret_.view(), "s ap traffic", transcript_hash);
  }
  [[nodiscard]] secret<H>
  exporter_master_secret(const crypto::digest_of<H>& transcript_hash) const noexcept {
    return derive_secret<H>(secret_.view(), "exp master", transcript_hash);
  }
  // Transcript: ClientHello...client Finished.
  [[nodiscard]] secret<H>
  resumption_master_secret(const crypto::digest_of<H>& transcript_hash) const noexcept {
    return derive_secret<H>(secret_.view(), "res master", transcript_hash);
  }

  [[nodiscard]] std::span<const std::byte, H::digest_size> view() const noexcept {
    return secret_.view();
  }

private:
  friend class handshake_secret<H>;
  explicit master_secret(secret<H> s) noexcept : secret_(std::move(s)) {}
  secret<H> secret_;
};

namespace detail {
// HKDF-Extract(Derive-Secret(from, "derived", ""), ikm) into a secret.
template <crypto::hash H>
secret<H> extract_next(std::span<const std::byte> from, std::span<const std::byte> ikm) noexcept {
  const secret<H> salt = derive_secret<H>(from, "derived", empty_hash<H>());
  auto d = crypto::hkdf_extract<H>(salt.view(), ikm);
  secret<H> s(d);
  crypto::wipe(d);
  return s;
}
} // namespace detail

template <crypto::hash H>
handshake_secret<H> early_secret<H>::handshake(std::span<const std::byte> ecdhe) const noexcept {
  return handshake_secret<H>(detail::extract_next<H>(secret_.view(), ecdhe));
}

template <crypto::hash H>
master_secret<H> handshake_secret<H>::master() const noexcept {
  const std::array<std::byte, H::digest_size> zeros{};
  return master_secret<H>(detail::extract_next<H>(secret_.view(), zeros));
}

// finished_key = HKDF-Expand-Label(BaseKey, "finished", "", Hash.length) (4.4.4). The
// base key is a handshake traffic secret, or a binder key for a PSK binder.
template <crypto::hash H>
[[nodiscard]] secret<H> finished_key(std::span<const std::byte, H::digest_size> base_key) noexcept {
  return expand_secret<H>(base_key, "finished", {});
}

// verify_data = HMAC(finished_key, Transcript-Hash(...)) (4.4.4); also the PSK binder.
template <crypto::hash H>
[[nodiscard]] crypto::digest_of<H>
verify_data(std::span<const std::byte, H::digest_size> finished_key_in,
            const crypto::digest_of<H>& transcript_hash) noexcept {
  return crypto::hmac<H>::mac(finished_key_in, transcript_hash);
}

// The receiver's check of a Finished or a binder, in constant time. False (decrypt_error,
// 4.4.4) when `received` differs or has another length.
template <crypto::hash H>
[[nodiscard]] bool check_verify_data(std::span<const std::byte, H::digest_size> finished_key_in,
                                     const crypto::digest_of<H>& transcript_hash,
                                     std::span<const std::byte> received) noexcept {
  auto expected = verify_data<H>(finished_key_in, transcript_hash);
  const bool ok = crypto::equal(expected, received);
  crypto::wipe(expected);
  return ok;
}

// application_traffic_secret_N+1 (7.2), for a KeyUpdate.
template <crypto::hash H>
[[nodiscard]] secret<H>
next_traffic_secret(std::span<const std::byte, H::digest_size> current) noexcept {
  return expand_secret<H>(current, "traffic upd", {});
}

// The PSK a ticket stands for (4.6.1): HKDF-Expand-Label(resumption_master_secret,
// "resumption", ticket_nonce, Hash.length). False when the nonce is longer than 255
// bytes (its wire length).
template <crypto::hash H>
[[nodiscard]] bool resumption_psk(std::span<const std::byte, H::digest_size> resumption_master,
                                  std::span<const std::byte> ticket_nonce,
                                  secret<H>& out) noexcept {
  return hkdf_expand_label<H>(resumption_master, "resumption", ticket_nonce, out.data());
}

// TLS-Exporter(label, context_value, out.size()) (7.5):
//   HKDF-Expand-Label(Derive-Secret(exporter_master, label, ""), "exporter",
//                     Hash(context_value), out.size())
// No context and an empty context are the same in TLS 1.3. False, with `out` untouched,
// when the label is longer than max_label or `out` longer than 255 * Hash.length.
template <crypto::hash H>
[[nodiscard]] bool tls_exporter(std::span<const std::byte, H::digest_size> exporter_master,
                                std::string_view label, std::span<const std::byte> context,
                                std::span<std::byte> out) noexcept {
  if (label.size() > max_label || out.size() > 255 * H::digest_size)
    return false;
  const auto per_label = derive_secret<H>(exporter_master, label, empty_hash<H>());
  H h;
  h.update(context);
  const auto context_hash = h.finish();
  return hkdf_expand_label<H>(per_label.view(), "exporter", context_hash, out);
}

// The record protection key and IV of a traffic secret (7.3).
template <std::size_t KeySize>
struct traffic_keys {
  secret_bytes<KeySize> key;
  secret_bytes<12> iv;
};

template <crypto::hash H, std::size_t KeySize>
[[nodiscard]] traffic_keys<KeySize>
derive_traffic_keys(std::span<const std::byte, H::digest_size> traffic_secret) noexcept {
  traffic_keys<KeySize> k;
  (void)hkdf_expand_label<H>(traffic_secret, "key", {}, k.key.data());
  (void)hkdf_expand_label<H>(traffic_secret, "iv", {}, k.iv.data());
  return k;
}

// The running transcript hash (4.4.1). A copy of the hash state is read at each point
// the schedule needs one, so the transcript is hashed once.
template <crypto::hash H>
class transcript {
public:
  // Adds one handshake message, with its 4-byte header.
  void update(std::span<const std::byte> message) noexcept { hash_.update(message); }
  [[nodiscard]] crypto::digest_of<H> current() const noexcept { return hash_.finish(); }

  // After a HelloRetryRequest: the first ClientHello (the only thing hashed so far) is
  // replaced by the synthetic message_hash message, Hash(ClientHello1) behind a
  // handshake header of type 254 (4.4.1). The HelloRetryRequest is added after this.
  void replace_with_message_hash() noexcept {
    const auto h = hash_.finish();
    hash_ = H{};
    const std::byte header[4] = {std::byte{254}, std::byte{0}, std::byte{0},
                                 static_cast<std::byte>(H::digest_size)};
    hash_.update(header);
    hash_.update(h);
  }

private:
  H hash_{};
};

} // namespace vtr::tls

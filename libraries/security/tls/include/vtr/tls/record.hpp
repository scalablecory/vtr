// The TLS 1.3 record layer (RFC 8446 section 5), sans-I/O.
//
// Receiving: the caller keeps received bytes in its own buffer (room for max_record
// bytes) and asks frame_record whether a whole record is there. A whole record is opened
// in place: open_plaintext before the peer's keys are in use, record_protection::open
// after. Both return the record's content type and its content (a view into the
// caller's buffer, padding removed), or the alert to send.
//
// Sending: write_plaintext_record frames content before keys exist;
// record_protection::seal builds a TLSInnerPlaintext (content, type, zero padding),
// encrypts it with the per-record nonce and writes header and ciphertext into the
// caller's buffer. The content may already sit at out[5] (sealed in place, no copy).
//
// What is checked on receipt, with the alert for each:
//   unknown outer content type                                 unexpected_message
//   plaintext record longer than 2^14, ciphertext than 2^14+256  record_overflow
//   decrypted TLSInnerPlaintext longer than 2^14 + 1           record_overflow
//   record that fails to decrypt (or is shorter than a tag)    bad_record_mac
//   inner plaintext with no non-zero byte (no content type)    unexpected_message
//   protected change_cipher_spec, or any other inner type      unexpected_message
//   change_cipher_spec unprotected but outside the window the
//     caller allows (between the first ClientHello and the peer's Finished), or not
//     exactly the byte 0x01                                    unexpected_message
//   unprotected handshake or alert record once keys are in use unexpected_message
//   application_data with no keys (outside an early-data skip) unexpected_message
//   empty handshake or alert record (5.1, 5.4), protected or not  unexpected_message
//   alert record that is not exactly one two-byte alert        decode_error
// legacy_record_version is not checked on receipt: RFC 8446 5.1 says it MUST be ignored
// for all purposes (a protected record's header is the AEAD's associated data, so there it
// is authenticated as received). It is written as 0x0303 (0x0301 may be asked for the
// first ClientHello).
//
// Sequence numbers: one per record and direction, reset by a key change. A key seals at
// most Suite::max_records records (RFC 8446 5.5's AEAD limit; key_update_due() turns
// true at half of it, for the connection to send a KeyUpdate); open refuses the record
// that would need sequence number 2^64 - 1, so the counter never wraps (decision 0047).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/tls/alert.hpp>
#include <vtr/tls/key_schedule.hpp>
#include <vtr/tls/suites.hpp>

namespace vtr::tls {

enum class content_type : std::uint8_t {
  invalid = 0,
  change_cipher_spec = 20,
  alert = 21,
  handshake = 22,
  application_data = 23,
};

inline constexpr std::size_t record_header_size = 5;
inline constexpr std::size_t max_plaintext = std::size_t{1} << 14;
inline constexpr std::size_t max_inner_plaintext = max_plaintext + 1;
inline constexpr std::size_t max_ciphertext = max_plaintext + 256;
// The largest record a receive buffer must hold.
inline constexpr std::size_t max_record = record_header_size + max_ciphertext;
inline constexpr std::uint16_t legacy_record_version = 0x0303;

struct record_header {
  content_type type = content_type::invalid;
  std::uint16_t version = 0;
  std::uint16_t length = 0;
};

// What frame_record found at the front of the received bytes. size == 0: not a whole
// record yet (header.length is valid once 5 bytes are there).
struct record_frame {
  std::size_t size = 0;
  record_header header;
};

// Parses the header at the front of `in` and says whether the whole record is there.
// Refuses an unknown content type and a length over its limit before the body arrives.
[[nodiscard]] result<record_frame> frame_record(std::span<const std::byte> in) noexcept;

// What the caller's handshake state allows on receipt; open functions update it.
struct receive_rules {
  // An unprotected change_cipher_spec (the single byte 0x01) is dropped: true from the
  // first ClientHello until the peer's Finished has been received (RFC 8446 5).
  bool ccs_allowed = false;
  // A server that rejected 0-RTT skips records it cannot open, up to this many bytes in
  // all (max_early_data_size, 4.2.10): with no read key (after a HelloRetryRequest) any
  // application_data record, with the handshake key those that fail to decrypt. The
  // first record that decrypts ends the skipping (the count drops to zero).
  std::uint32_t early_data_skip = 0;
  // An unprotected alert is the peer's, read as before its keys: a peer sends its alerts
  // under its current keys (RFC 8446 6), and a client that refuses the ServerHello has
  // none yet. A server sets it when it installs the client's handshake key; the first
  // record that opens under that key clears it.
  bool plain_alert_allowed = false;
};

// A received record's content. `dropped`: nothing to deliver (a compatibility
// change_cipher_spec, or skipped early data); read the next record.
struct record {
  content_type type = content_type::invalid;
  std::span<std::byte> content;
  bool dropped = false;
};

// Opens a whole record (frame_record's size) received while the peer's keys are not in
// use: handshake, alert, and the compatibility change_cipher_spec.
[[nodiscard]] result<record> open_plaintext(std::span<std::byte> rec,
                                            receive_rules& rules) noexcept;

// Writes an unprotected record (a ClientHello, ServerHello or HelloRetryRequest, an
// alert before keys, a compatibility change_cipher_spec) into `out`; its size, or
// internal_error when the content is empty or over 2^14 bytes or `out` is too small.
[[nodiscard]] result<std::size_t>
write_plaintext_record(content_type type, std::span<const std::byte> content,
                       std::span<std::byte> out,
                       std::uint16_t version = legacy_record_version) noexcept;

namespace detail {
// The checks on a decrypted TLSInnerPlaintext (`inner` = content, type, padding):
// strips the padding and checks the type and content length.
[[nodiscard]] result<record> parse_inner(std::span<std::byte> inner) noexcept;
// The checks on the outer record before decryption, shared by every suite. Returns the
// body when it is to be decrypted, an empty span with `dropped` set for a compatibility
// change_cipher_spec.
[[nodiscard]] result<record> classify_protected(std::span<std::byte> rec,
                                                receive_rules& rules) noexcept;
} // namespace detail

// One direction's record protection with one cipher suite: the traffic secret, the key
// and IV derived from it (7.3), and the sequence number.
template <cipher_suite Suite>
class record_protection {
public:
  using hash = typename Suite::hash;
  using aead = typename Suite::aead;
  static constexpr std::size_t tag_size = aead::tag_size;

  explicit record_protection(std::span<const std::byte, hash::digest_size> traffic_secret,
                             crypto::cpu_features f = {}) noexcept
      : traffic_(traffic_secret), features_(f), aead_(keyed(traffic_secret, f, iv_)) {}

  // KeyUpdate (4.6.3, 7.2): the next traffic secret, its key and IV, sequence number 0.
  void update_key() noexcept {
    traffic_ = next_traffic_secret<hash>(traffic_.view());
    aead_ = keyed(traffic_.view(), features_, iv_);
    seq_ = 0;
  }

  // The size of the record seal writes for `content` bytes and `padding` zeros.
  [[nodiscard]] static constexpr std::size_t sealed_size(std::size_t content,
                                                         std::size_t padding = 0) noexcept {
    return record_header_size + content + 1 + padding + tag_size;
  }

  // Seals `content` of `type` with `padding` zero bytes into `out` (sealed_size bytes);
  // the record's size. `content` may lie anywhere in `out`, at out[5] for no copy.
  // internal_error: content over 2^14 bytes, inner plaintext over 2^14 + 1, an empty
  // handshake or non-two-byte alert, `out` too small, or the key's record limit reached
  // (key_update_due() was ignored).
  [[nodiscard]] result<std::size_t> seal(content_type type, std::span<const std::byte> content,
                                         std::size_t padding, std::span<std::byte> out) noexcept {
    if (content.size() > max_plaintext || padding > max_inner_plaintext - 1 - content.size() ||
        (type == content_type::handshake && content.empty()) ||
        (type == content_type::alert && content.size() != 2) ||
        type == content_type::change_cipher_spec || type == content_type::invalid)
      return std::unexpected(alert::internal_error);
    const std::size_t total = sealed_size(content.size(), padding);
    if (out.size() < total || seq_ >= Suite::max_records)
      return std::unexpected(alert::internal_error);
    const std::size_t inner = content.size() + 1 + padding;
    std::byte* body = out.data() + record_header_size;
    if (content.data() != body && !content.empty())
      std::memmove(body, content.data(), content.size());
    body[content.size()] = static_cast<std::byte>(type);
    std::memset(body + content.size() + 1, 0, padding);
    const std::size_t length = inner + tag_size;
    out[0] = static_cast<std::byte>(content_type::application_data);
    out[1] = std::byte{0x03};
    out[2] = std::byte{0x03};
    out[3] = static_cast<std::byte>(length >> 8);
    out[4] = static_cast<std::byte>(length);
    std::byte nonce[12];
    make_nonce(nonce);
    if (!aead_.seal(std::span<const std::byte, 12>(nonce), out.first(record_header_size),
                    std::span<const std::byte>(body, inner), std::span(body, length)))
      return std::unexpected(alert::internal_error);
    ++seq_;
    return total;
  }

  // Opens a whole record (frame_record's size) in place; see the file comment for what
  // is refused. The content is a view into `rec`.
  [[nodiscard]] result<record> open(std::span<std::byte> rec, receive_rules& rules) noexcept {
    auto outer = detail::classify_protected(rec, rules);
    if (!outer || outer->dropped || outer->type != content_type::application_data)
      return outer; // an error, a compatibility change_cipher_spec or an unprotected alert
    const std::span<std::byte> body = outer->content;
    if (seq_ >= sequence_limit)
      return std::unexpected(alert::unexpected_message);
    // A tag alone authenticates an empty inner plaintext, which parse_inner refuses as
    // having no content type (unexpected_message, 5.4); shorter cannot be opened.
    bool ok = body.size() >= tag_size;
    if (ok) {
      std::byte nonce[12];
      make_nonce(nonce);
      ok = aead_.open(std::span<const std::byte, 12>(nonce), rec.first(record_header_size), body,
                      body.first(body.size() - tag_size));
    }
    if (!ok) {
      if (rules.early_data_skip != 0) {
        if (body.size() > rules.early_data_skip)
          return std::unexpected(alert::unexpected_message);
        rules.early_data_skip -= static_cast<std::uint32_t>(body.size());
        return record{content_type::application_data, {}, true};
      }
      return std::unexpected(alert::bad_record_mac);
    }
    rules.early_data_skip = 0;
    rules.plain_alert_allowed = false;
    ++seq_;
    return detail::parse_inner(body.first(body.size() - tag_size));
  }

  // True once half the key's record limit is used: time to send a KeyUpdate.
  [[nodiscard]] bool key_update_due() const noexcept { return seq_ >= Suite::max_records / 2; }
  [[nodiscard]] std::uint64_t sequence() const noexcept { return seq_; }
  // For tests of the limits: start at another sequence number.
  void set_sequence(std::uint64_t s) noexcept { seq_ = s; }

private:
  static aead keyed(std::span<const std::byte, hash::digest_size> secret_in, crypto::cpu_features f,
                    secret_bytes<12>& iv) noexcept {
    auto k = derive_traffic_keys<hash, aead::key_size>(secret_in);
    iv = std::move(k.iv);
    return Suite::make(k.key.view(), f);
  }

  // The per-record nonce (5.3): the IV XOR the sequence number, big-endian, left-padded.
  void make_nonce(std::byte (&nonce)[12]) const noexcept {
    const auto iv = iv_.view();
    for (std::size_t i = 0; i < 12; ++i)
      nonce[i] = iv[i];
    for (std::size_t i = 0; i < 8; ++i)
      nonce[4 + i] ^= static_cast<std::byte>(seq_ >> (56 - 8 * i));
  }

  secret<hash> traffic_;
  crypto::cpu_features features_;
  secret_bytes<12> iv_;
  aead aead_;
  std::uint64_t seq_ = 0;
};

} // namespace vtr::tls

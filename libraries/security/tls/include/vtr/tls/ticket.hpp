// A server's session tickets (RFC 8446 4.6.1, 4.2.11): the resumption state is sealed into
// the ticket itself (no server-side store), with an AEAD key drawn from the caller's
// generator and rotated by the caller (decision 0045).
//
// What a ticket carries (ticket_state, version 2, 20 + 2 * PSK bytes): the cipher suite,
// the time it was issued (Unix ms), its lifetime, the ticket_age_add sent with it, the
// PSK (HKDF-Expand-Label(resumption_master_secret, "resumption", nonce), 4.6.1) and the
// hash of the server name and ALPN protocol it was issued under.
//
// ticket_keys<A> seals with the AEAD A under the current key: ticket = key id (4 bytes) ||
// counter (8 bytes) || ciphertext || tag, the 12 bytes being the nonce and the associated
// data. The counter makes every nonce of a key unique; a key seals at most 2^32 tickets
// (then seal refuses until the next rotation). rotate() draws a new key and keeps the
// previous one for opening, so a ticket outlives one rotation and not two. A ticket that
// does not open (forged, altered, from an older key) is refused, and the server falls back
// to a full handshake (4.2.11: an unusable PSK is not an error).
//
// A server takes any `ticket_sealer` through ticket_ref (tests substitute fixed tickets).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>
#include <vtr/crypto/aes_gcm.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/concepts.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/tls/key_schedule.hpp>

namespace vtr::tls {

struct ticket_state {
  std::uint16_t suite = 0;
  std::uint64_t issued_ms = 0;
  std::uint32_t lifetime = 0; // seconds
  std::uint32_t age_add = 0;
  secret_bytes<48> psk;
  std::uint8_t psk_size = 0;
  // Hash(server name, ALPN) of the connection that issued it (connection.hpp's
  // session_binding), psk_size bytes: a ticket resumes only the same name and protocol.
  std::array<std::byte, 48> binding{};
};

inline constexpr std::size_t ticket_state_header = 20;
inline constexpr std::size_t max_ticket_state = ticket_state_header + 2 * 48;

// The plaintext of a ticket; its size (0 if `out` is too small or the PSK too long).
inline std::size_t encode_ticket_state(const ticket_state& t, std::span<std::byte> out) noexcept {
  if (t.psk_size > 48 || out.size() < ticket_state_header + 2 * std::size_t{t.psk_size})
    return 0;
  out[0] = std::byte{2};
  out[1] = static_cast<std::byte>(t.suite >> 8);
  out[2] = static_cast<std::byte>(t.suite);
  crypto::store_be64(out.data() + 3, t.issued_ms);
  crypto::store_be32(out.data() + 11, t.lifetime);
  crypto::store_be32(out.data() + 15, t.age_add);
  out[19] = static_cast<std::byte>(t.psk_size);
  std::memcpy(out.data() + ticket_state_header, t.psk.view().data(), t.psk_size);
  std::memcpy(out.data() + ticket_state_header + t.psk_size, t.binding.data(), t.psk_size);
  return ticket_state_header + 2 * std::size_t{t.psk_size};
}

// Reads a plaintext encode_ticket_state wrote; nullopt for anything else.
inline std::optional<ticket_state> decode_ticket_state(std::span<const std::byte> in) noexcept {
  if (in.size() < ticket_state_header || in[0] != std::byte{2})
    return std::nullopt;
  const std::size_t psk = std::to_integer<std::size_t>(in[19]);
  if (psk > 48 || in.size() != ticket_state_header + 2 * psk)
    return std::nullopt;
  ticket_state t;
  t.suite = static_cast<std::uint16_t>((std::to_integer<unsigned>(in[1]) << 8) |
                                       std::to_integer<unsigned>(in[2]));
  t.issued_ms = crypto::load_be64(in.data() + 3);
  t.lifetime = crypto::load_be32(in.data() + 11);
  t.age_add = crypto::load_be32(in.data() + 15);
  t.psk_size = static_cast<std::uint8_t>(psk);
  std::memcpy(t.psk.data().data(), in.data() + ticket_state_header, psk);
  std::memcpy(t.binding.data(), in.data() + ticket_state_header + psk, psk);
  return t;
}

// seal(plaintext, out): the ticket's size in `out`, 0 when it cannot seal.
// open(ticket, out): the plaintext's size in `out`, 0 when the ticket is not one of its own.
template <class T>
concept ticket_sealer = requires(T& t, std::span<const std::byte> in, std::span<std::byte> out) {
  { t.seal(in, out) } -> std::same_as<std::size_t>;
  { t.open(in, out) } -> std::same_as<std::size_t>;
};

class ticket_ref {
public:
  // No tickets: none are issued and none open.
  ticket_ref() noexcept = default;
  template <ticket_sealer T>
    requires(!std::same_as<std::remove_cv_t<T>, ticket_ref>)
  explicit ticket_ref(T& t) noexcept
      : ctx_(&t),
        seal_([](void* p, std::span<const std::byte> in, std::span<std::byte> out) noexcept {
          return static_cast<T*>(p)->seal(in, out);
        }),
        open_([](void* p, std::span<const std::byte> in, std::span<std::byte> out) noexcept {
          return static_cast<T*>(p)->open(in, out);
        }) {}
  [[nodiscard]] explicit operator bool() const noexcept { return ctx_ != nullptr; }
  [[nodiscard]] std::size_t seal(std::span<const std::byte> in,
                                 std::span<std::byte> out) const noexcept {
    return ctx_ ? seal_(ctx_, in, out) : 0;
  }
  [[nodiscard]] std::size_t open(std::span<const std::byte> in,
                                 std::span<std::byte> out) const noexcept {
    return ctx_ ? open_(ctx_, in, out) : 0;
  }

private:
  using fn = std::size_t (*)(void*, std::span<const std::byte>, std::span<std::byte>) noexcept;
  void* ctx_ = nullptr;
  fn seal_ = nullptr;
  fn open_ = nullptr;
};

template <class>
struct ticket_keys_test_access;

struct ticket_key_stats {
  std::uint64_t sealed = 0;
  std::uint64_t opened = 0;
  std::uint64_t refused = 0;   // unknown key, failed tag, malformed
  std::uint64_t exhausted = 0; // seal refused: no key yet, or the key's 2^32 tickets used
  std::uint64_t rotations = 0;
};

template <crypto::aead A = crypto::aes256_gcm>
class ticket_keys {
public:
  static constexpr std::size_t nonce_size = 12;
  static constexpr std::size_t overhead = nonce_size + A::tag_size;
  static constexpr std::uint64_t max_per_key = std::uint64_t{1} << 32;

  explicit ticket_keys(crypto::cpu_features f = {}) noexcept : cpu_(f) {}

  // A new current key from `rng`; the current one is kept for opening. False (nothing
  // changed) when the generator fails.
  template <class Rng>
  [[nodiscard]] bool rotate(Rng& rng) noexcept {
    secret_bytes<A::key_size> raw;
    if (!rng.generate(raw.data()))
      return false;
    previous_ = std::move(current_);
    current_.emplace(make(raw.view()));
    current_->id = id_++;
    ++stats_.rotations;
    return true;
  }

  std::size_t seal(std::span<const std::byte> plaintext, std::span<std::byte> out) noexcept {
    if (!current_ || current_->counter >= max_per_key) {
      ++stats_.exhausted;
      return 0;
    }
    const std::size_t total = overhead + plaintext.size();
    if (out.size() < total)
      return 0;
    std::byte* nonce = out.data();
    crypto::store_be32(nonce, current_->id);
    crypto::store_be64(nonce + 4, current_->counter++);
    const std::span<const std::byte, nonce_size> n(nonce, nonce_size);
    if (!current_->aead.seal(n, n, plaintext,
                             out.subspan(nonce_size, plaintext.size() + A::tag_size)))
      return 0;
    ++stats_.sealed;
    return total;
  }

  std::size_t open(std::span<const std::byte> ticket, std::span<std::byte> out) noexcept {
    if (ticket.size() < overhead || out.size() < ticket.size() - overhead) {
      ++stats_.refused;
      return 0;
    }
    const std::uint32_t id = crypto::load_be32(ticket.data());
    key* k = current_ && current_->id == id     ? &*current_
             : previous_ && previous_->id == id ? &*previous_
                                                : nullptr;
    const std::size_t n = ticket.size() - overhead;
    const std::span<const std::byte, nonce_size> nonce(ticket.data(), nonce_size);
    if (k == nullptr || !k->aead.open(nonce, nonce, ticket.subspan(nonce_size), out.first(n))) {
      ++stats_.refused;
      return 0;
    }
    ++stats_.opened;
    return n;
  }

  [[nodiscard]] const ticket_key_stats& stats() const noexcept { return stats_; }

private:
  // Tests reach the counter through a specialization of this template (no code unless one
  // is defined and used).
  template <class>
  friend struct ticket_keys_test_access;

  struct key {
    A aead;
    std::uint32_t id = 0;
    std::uint64_t counter = 0;
  };

  key make(std::span<const std::byte, A::key_size> raw) const noexcept {
    if constexpr (std::is_constructible_v<A, std::span<const std::byte, A::key_size>,
                                          crypto::cpu_features>)
      return key{A(raw, cpu_)};
    else
      return key{A(raw)};
  }

  std::optional<key> current_;
  std::optional<key> previous_;
  crypto::cpu_features cpu_;
  std::uint32_t id_ = 0;
  ticket_key_stats stats_;
};

static_assert(ticket_sealer<ticket_keys<>>);

} // namespace vtr::tls

// The key and the certificate that a server of vtr/web/https.hpp shows: made, taken from what
// was kept, and renewed. It depends on no network and on no place.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/web/detail/serving.hpp>
#include <vtr/web/kept_identity.hpp>

namespace vtr::web::detail {

// A value with a secret in it, which is wiped when it goes.
template <class T>
struct wiped {
  T value{};
  wiped() = default;
  wiped(const wiped&) = delete;
  wiped& operator=(const wiped&) = delete;
  ~wiped() { crypto::wipe_object(value); }
};

// The names that a certificate is for, beside localhost and the loopback addresses. They are the
// caller's, and none of this keeps them.
struct certified_names {
  std::span<const std::string_view> called; // web::called's: host names and addresses
  // The name of web::found_as, "lamp.local", or empty. The certificate is for lamp-2.local to
  // lamp-9.local too (last_certified_number), which the server may have after a rename.
  std::string_view local;
};

// It does not move: the certificate that TLS sends lies in it.
class own_identity {
public:
  using signer = crypto::ecdsa_p256_sha256::signer;

  own_identity() = default;
  own_identity(const own_identity&) = delete;
  own_identity& operator=(const own_identity&) = delete;

  // Takes the key that was kept, and its certificate if that is for `names` and has not run out
  // at `now` (seconds since 1970; empty where nobody knows). Whether it took both.
  // Throws: malformed_data (https_error::key_damaged) when they are none, or not a pair.
  bool take(const kept_identity& kept, const certified_names& names,
            std::optional<std::int64_t> now);
  // The same from the bytes of a file. Throws: also state_conflict (key_foreign).
  bool take_file(std::span<const std::byte> file, const certified_names& names,
                 std::optional<std::int64_t> now);
  // Makes a certificate for localhost, this machine's loopback addresses and `names`, and a key
  // if there is none yet. The certificate does not run out.
  // Throws: invalid_argument (bad_name, too_many_names); io_failure (no_random_numbers).
  void make(const certified_names& names, random::entropy_ref chance);

  // Both, to keep. Its caller wipes it.
  void to_keep(kept_identity& out) const noexcept;

  [[nodiscard]] const signer& key() const noexcept { return *signer_; }
  [[nodiscard]] std::span<const std::byte> certificate() const noexcept {
    return std::span(certificate_).first(size_);
  }
  // As TLS takes it; it refers to this object.
  [[nodiscard]] tls::certificate_chain chain() const noexcept { return {&whole_, 1}; }

private:
  void set_size(std::size_t size) noexcept;

  std::optional<crypto::ecdsa_p256_sha256::key> key_;
  std::optional<signer> signer_;
  std::array<std::byte, 32> names_{};
  std::array<std::byte, kept_identity::most_certificate> certificate_{};
  std::size_t size_ = 0;
  std::span<const std::byte> whole_; // certificate()
};

// "its certificate is its own, so browsers ask before they trust it: SHA-256 AB:CD:..."
line certificate_line(std::span<const std::byte> der) noexcept;
// "house.key holds the server's key, and others on this machine can read it: chmod 600 helps, or
// another owner or disk if that changes nothing". One of the two is true.
line open_file_line(std::string_view path, bool can_read, bool can_write) noexcept;
// The answer to a client that speaks plain HTTP to a port for https; empty without a buffer.
vtr::lease https_reply(buffer_pool& from) noexcept;

} // namespace vtr::web::detail

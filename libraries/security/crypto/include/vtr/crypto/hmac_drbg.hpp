// HMAC_DRBG with SHA-256 (SP 800-90A Rev. 1, 10.1.2): the deterministic random bit
// generator behind key generation and the hedged ECDSA nonces, seeded and reseeded from
// the platform entropy source (random::entropy_source; decision 0045).
//
// Security strength 256 bits. Instantiation reads 48 bytes from the source in one call:
// 32 bytes of entropy input and a 16-byte nonce (SP 800-90A 8.6.7 allows the nonce to come
// from the entropy source), followed by the optional personalization string. A reseed
// reads 32 bytes. With `prediction_resistance` set, every generate request reseeds first
// (SP 800-90A 9.3.1: the additional input goes into the reseed, and the generation then
// uses none); otherwise the generator reseeds itself when `reseed_interval` requests have
// been served (at most 2^48, SP 800-90A table 2), and on `reseed()`.
//
// Failure: a source that cannot deliver fails instantiate (error::entropy_failure), and
// fails reseed and generate (false), leaving the state and the output untouched; a later
// call tries the source again. The working state (K, V) is wiped when the object dies.
// Not copyable (two copies would emit the same bits); movable: the source is wiped and
// dead, so its generate and reseed return false for the rest of its life (reseed_counter()
// is 0) rather than emitting the fixed stream of an all-zero state.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/crypto/error.hpp>
#include <vtr/random/entropy.hpp>

namespace vtr::crypto {

struct hmac_drbg_config {
  // The platform entropy source. No default: a composition that forgets it does not
  // compile. The source must outlive the generator.
  random::entropy_ref entropy;
  // Distinguishes this instance (a device identity, a purpose label); may be empty.
  std::span<const std::byte> personalization = {};
  bool prediction_resistance = false;
  std::uint64_t reseed_interval = std::uint64_t(1) << 32;
};

class hmac_drbg {
public:
  static constexpr std::size_t security_strength = 32; // bytes
  static constexpr std::size_t entropy_size = 32;
  static constexpr std::size_t nonce_size = 16;
  static constexpr std::size_t max_request = 65536; // 2^19 bits (SP 800-90A table 2)
  static constexpr std::uint64_t max_reseed_interval = std::uint64_t(1) << 48;

  // SP 800-90A 9.1 and 10.1.2.3. A reseed_interval of 0 or above 2^48 is clamped to 1 or
  // 2^48.
  [[nodiscard]] static std::expected<hmac_drbg, error>
  instantiate(const hmac_drbg_config& config) noexcept;

  hmac_drbg(const hmac_drbg&) = delete;
  hmac_drbg& operator=(const hmac_drbg&) = delete;
  hmac_drbg(hmac_drbg&& o) noexcept;
  hmac_drbg& operator=(hmac_drbg&& o) noexcept;
  ~hmac_drbg();

  // SP 800-90A 9.2 and 10.1.2.4: fresh entropy and the additional input into the state.
  [[nodiscard]] bool reseed(std::span<const std::byte> additional = {}) noexcept;

  // SP 800-90A 9.3 and 10.1.2.5: fills `out` (at most max_request bytes; false beyond
  // that, and when a needed reseed fails, with `out` untouched).
  [[nodiscard]] bool generate(std::span<std::byte> out,
                              std::span<const std::byte> additional = {}) noexcept;

  // Requests served since the last (re)seed, plus one (SP 800-90A's reseed_counter); 0 in
  // a moved-from generator.
  [[nodiscard]] std::uint64_t reseed_counter() const noexcept { return counter_; }

private:
  explicit hmac_drbg(const hmac_drbg_config& c) noexcept;
  void kill() noexcept;
  // HMAC_DRBG_Update (10.1.2.2) with provided_data = a || b || c.
  void update(std::span<const std::byte> a, std::span<const std::byte> b = {},
              std::span<const std::byte> c = {}) noexcept;

  random::entropy_ref entropy_;
  std::array<std::byte, 32> k_{};
  std::array<std::byte, 32> v_{};
  std::uint64_t counter_ = 0;
  std::uint64_t interval_ = 0;
  bool prediction_resistance_ = false;
};

} // namespace vtr::crypto

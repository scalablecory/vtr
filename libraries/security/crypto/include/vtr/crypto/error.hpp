// Why a public-key operation or the DRBG failed.
#pragma once

#include <cstdint>

namespace vtr::crypto {

enum class error : std::uint8_t {
  entropy_failure,     // the entropy source could not deliver (instantiate, reseed)
  request_too_large,   // a DRBG request beyond its per-call limit
  invalid_public_key,  // a peer's key: wrong size, not on the curve, coordinates >= p
  invalid_private_key, // zero, or not below the group order
  zero_shared_secret,  // X25519's all-zero output (a small-order peer key), or infinity
  retries_exhausted,   // a rejection loop that should end at once did not (bounded)
};

} // namespace vtr::crypto

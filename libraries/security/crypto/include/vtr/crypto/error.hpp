// Why a public-key operation or the DRBG failed. The older functions return these in a
// std::expected; those that take the source of chance themselves throw them (decision 0242).
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::crypto {

enum class error : std::uint8_t {
  entropy_failure,     // the entropy source could not deliver (instantiate, reseed)
  request_too_large,   // a DRBG request beyond its per-call limit
  invalid_public_key,  // a peer's key: wrong size, not on the curve, coordinates >= p
  invalid_private_key, // the wrong size, zero, or not below the group order
  zero_shared_secret,  // X25519's all-zero output (a small-order peer key), or infinity
  retries_exhausted,   // a rejection loop that should end at once did not (bounded)
  empty_passphrase,    // no words to make a key of
  cost_too_low,        // an argon2_cost with which words are tried too fast
  not_a_kept_password, // what check_password was given to compare with is no line of
                       // keep_password's
  kept_too_costly,     // it is one, and asks for more memory or work than any check allows
  cost_too_high,       // an argon2_cost whose lines would be kept_too_costly
};

// What happened, for whoever runs the program: a static text.
[[nodiscard]] constexpr const char* describe(error why) noexcept {
  switch (why) {
  case error::entropy_failure:
    return "the system gave no random bytes, so nothing was made with them";
  case error::request_too_large:
    return "more random bytes were asked for at once than the generator gives";
  case error::invalid_public_key:
    return "this is no public key: is it whole, and of the right kind?";
  case error::invalid_private_key:
    return "this is no private key: is the file whole, and was it ever filled in?";
  case error::zero_shared_secret:
    return "the other side's public key gives no secret, so it is refused";
  case error::retries_exhausted:
    return "the random numbers did not fit again and again: is their source broken?";
  case error::empty_passphrase:
    return "the passphrase is empty, and would keep nobody out";
  case error::cost_too_low:
    return "the program asks for so little memory or work that many passphrases can be tried in a "
           "short time; argon2_cost counts KiB, so 64 MiB are 64 * 1024";
  case error::not_a_kept_password:
    return "what is kept for this user is no line that begins with $argon2id$v=19$ and is whole: "
           "it may be the password itself, another program's form, or cut off by a column that "
           "takes fewer than 118 characters";
  case error::kept_too_costly:
    return "the line that is kept for this user asks for more than 1 GiB of memory or many "
           "seconds of work, which no login is worth: it may be damaged";
  case error::cost_too_high:
    return "the program asks for more than 1 GiB of memory, more than 64 lanes or many seconds of "
           "work for each password; argon2_cost counts KiB, so 64 MiB are 64 * 1024";
  }
  return "unknown error";
}

// The codes as details of a vtr failure (decision 0096).
inline constexpr error_domain crypto_error_domain{
    "crypto", [](std::uint16_t detail) noexcept { return describe(static_cast<error>(detail)); }};
constexpr const error_domain& domain_of(error) noexcept { return crypto_error_domain; }

constexpr errc to_errc(error why) noexcept {
  switch (why) {
  case error::entropy_failure:
  case error::retries_exhausted:
    return errc::io_failure;
  case error::not_a_kept_password:
  case error::kept_too_costly:
    return errc::malformed;
  case error::request_too_large:
  case error::invalid_public_key:
  case error::invalid_private_key:
  case error::zero_shared_secret:
  case error::empty_passphrase:
  case error::cost_too_low:
  case error::cost_too_high:
    break;
  }
  return errc::invalid_argument;
}

} // namespace vtr::crypto

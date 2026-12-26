// Why there is no secure connection to a server that was reached: what tls::connect and
// tls::over throw (vtr/tls/connect.hpp).
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::tls {

// Each has its text below, which reads well behind the name of the server.
enum class connect_error : std::uint8_t {
  // Its certificate.
  expired,
  not_yet_valid,
  other_name,        // it is for another name
  unknown_authority, // nobody that is trusted here has signed it
  distrusted,        // the system refuses it, or one above it, whoever signed it
  other_certificate, // it is not the one that `exactly` names
  bad_certificate,   // anything else that is wrong with it
  // The server.
  not_tls,           // what it answers is no TLS
  no_common_version, // it speaks TLS, and not 1.3, or none of the ciphers
  refused,           // it said no
  broken,            // it broke the protocol, or somebody changed its messages on the way
  cut_off,           // it hung up during the handshake
  timed_out,
  // This machine, or the call.
  no_authorities,
  no_clock,
  clock_not_set,
  bad_name,        // neither a host name nor an address
  bad_fingerprint, // the text for `exactly` is none
  no_random_numbers,
  no_memory,
};

constexpr error_list<connect_error, 20> errors_of(connect_error) noexcept {
  using enum connect_error;
  return {"tls connect",
          {{expired, "its certificate has expired"},
           {not_yet_valid, "its certificate is not valid yet"},
           {other_name, "its certificate is for another name"},
           {unknown_authority, "its certificate is from nobody that is trusted here"},
           {distrusted, "its certificate, or one that vouches for it, is on this system's list of "
                        "those not to trust"},
           {other_certificate, "its certificate is not the one that is expected of it"},
           {bad_certificate, "its certificate cannot be accepted"},
           {not_tls, "it does not speak TLS"},
           {no_common_version, "it does not speak TLS 1.3, or none of the ciphers known here"},
           {refused, "it refused the secure connection"},
           {broken, "its secure connection is damaged or breaks the rules of TLS"},
           {cut_off, "it hung up before the connection was secure"},
           {timed_out, "there was no secure connection in time"},
           {no_authorities, "nothing says which authorities to trust: this network knows none, "
                            "and the option `authorities` was not given"},
           {no_clock, "nothing says what time it is, to check a certificate: this network does "
                      "not know, and the option `clock` was not given"},
           {clock_not_set, "this machine's clock is not set, so no certificate can be checked"},
           {bad_name, "that is not a name or an address that a certificate can be for"},
           {bad_fingerprint, "the option `exactly` takes a certificate's SHA-256 fingerprint "
                             "whole: 32 pairs of digits with colons between them"},
           {no_random_numbers, "this machine gives no random numbers"},
           {no_memory, "there is no memory left for a secure connection"}}};
}
constexpr errc to_errc(connect_error code) noexcept {
  using enum connect_error;
  switch (code) {
  case expired:
  case not_yet_valid:
  case other_name:
  case unknown_authority:
  case distrusted:
  case other_certificate:
  case bad_certificate:
    return errc::authentication;
  case not_tls:
  case no_common_version:
  case broken:
    return errc::protocol_violation;
  case refused:
    return errc::connection_refused;
  case cut_off:
    return errc::connection_reset;
  case timed_out:
    return errc::timed_out;
  case no_authorities:
  case no_clock:
  case clock_not_set:
    return errc::not_found;
  case bad_name:
  case bad_fingerprint:
    return errc::invalid_argument;
  case no_random_numbers:
    return errc::io_failure;
  case no_memory:
    break;
  }
  return errc::no_space;
}

} // namespace vtr::tls

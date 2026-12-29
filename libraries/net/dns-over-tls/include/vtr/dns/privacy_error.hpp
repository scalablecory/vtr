// Why names could not be looked up in private, and what is wrong with a list of private name
// servers (vtr/dns/over_tls.hpp).
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>
#include <vtr/dns/kept_connections.hpp>
#include <vtr/tls/connect_error.hpp>
#include <vtr/x509/anchors_error.hpp>

namespace vtr::dns {

// Why no private name server could be asked. Nobody was asked in the clear instead. A domain of
// its own, so that a program can tell this case from a web server that is down
// (no_private_names), and one without over_tls has none of these texts.
enum class privacy_error : std::uint8_t {
  nobody_answers,    // no connection to it, or it took one and said nothing
  expired,           // its certificate
  not_yet_valid,     //
  other_name,        // it is for another name than the program gave
  unknown_authority, //
  distrusted,        //
  other_certificate, // not the one that `exactly` names
  bad_certificate,   // anything else that is wrong with it
  not_tls,           // it speaks no TLS, or no version or cipher that is known here
  refused,           // it ended the handshake
  no_dns,            // what it says over the secure connection is no DNS
  hung_up,           // it closes every connection without an answer
  clock_not_set,     // this machine's: no certificate can be checked
  own_authorities,   // this system's list of authorities cannot be read
  no_random_numbers, //
  no_memory,         //
};

constexpr error_list<privacy_error, 16> errors_of(privacy_error) noexcept {
  using enum privacy_error;
  return {"private names",
          {{nobody_answers, "names could not be looked up in private: the name server cannot "
                            "be reached, or does not answer"},
           {expired, "names could not be looked up in private: the name server's certificate has "
                     "expired"},
           {not_yet_valid, "names could not be looked up in private: the name server's certificate "
                           "is not valid yet, by this machine's clock"},
           {other_name, "names could not be looked up in private: the name server's certificate is "
                        "for another name"},
           {unknown_authority, "names could not be looked up in private: the name server's "
                               "certificate is from nobody that is trusted here"},
           {distrusted, "names could not be looked up in private: this system distrusts the name "
                        "server's certificate, or one that vouches for it"},
           {other_certificate, "names could not be looked up in private: the name server's "
                               "certificate is not the one that is expected of it"},
           {bad_certificate, "names could not be looked up in private: the name server's "
                             "certificate cannot be accepted"},
           {not_tls, "names could not be looked up in private: what answers there does not speak "
                     "TLS 1.3"},
           {refused, "names could not be looked up in private: the name server broke off the "
                     "secure connection"},
           {no_dns, "names could not be looked up in private: what answers there is no name "
                    "server"},
           {hung_up, "names could not be looked up in private: the name server hangs up without an "
                     "answer"},
           {clock_not_set, "names could not be looked up in private: this machine's clock is not "
                           "set, so the name server's certificate cannot be checked"},
           {own_authorities, "names could not be looked up in private: this system has no "
                             "list of the authorities that it trusts, or one that cannot be read"},
           {no_random_numbers, "names could not be looked up in private: this machine gives no "
                               "random numbers"},
           {no_memory, "names could not be looked up in private: there is no memory left for a "
                       "secure connection"}}};
}
constexpr errc to_errc(privacy_error code) noexcept {
  using enum privacy_error;
  switch (code) {
  case nobody_answers:
    return errc::host_unreachable;
  case expired:
  case not_yet_valid:
  case other_name:
  case unknown_authority:
  case distrusted:
  case other_certificate:
  case bad_certificate:
    return errc::authentication;
  case not_tls:
  case no_dns:
    return errc::protocol_violation;
  case refused:
    return errc::connection_refused;
  case hung_up:
    return errc::connection_reset;
  case clock_not_set:
    return errc::not_found;
  case own_authorities:
  case no_random_numbers:
    return errc::io_failure;
  case no_memory:
    break;
  }
  return errc::no_space;
}

// Whether that is why something failed: no private name server could be asked. The request did not
// leave, and the name that was wanted went to nobody.
[[nodiscard]] inline bool no_private_names(const failure& what) noexcept {
  return what.domain() == &core_detail::listed_domain<privacy_error>;
}

// What is wrong with the list of servers that a program gives.
enum class server_list_error : std::uint8_t {
  how_many,    // none, or more than three
  bad_address, // no IPv4 or IPv6 address, or the one that stands for all
  bad_name,    // none, or no host name
  port_53,     // or 0
  twice,       // two of them have one address and port
};
constexpr error_list<server_list_error, 5> errors_of(server_list_error) noexcept {
  using enum server_list_error;
  return {"private name servers",
          {{how_many, "over_tls takes one to three name servers"},
           {bad_address, "a private name server's `address` has to be an IPv4 or IPv6 address: a "
                         "name would have to be looked up first, for everybody to see"},
           {bad_name, "a private name server needs a `name`, the one in its certificate, or "
                      "`exactly`, the certificate itself"},
           {port_53, "a private name server has another port than 53, which is for names in the "
                     "clear: 853 is usual"},
           {twice, "two of the private name servers have the same address"}}};
}

namespace detail {

[[noreturn, gnu::cold]] inline void raise_privacy_error(privacy_error code) {
  switch (to_errc(code)) {
  case errc::authentication:
    raise<authentication_failure>(code);
  case errc::protocol_violation:
    raise<protocol_failure>(code);
  case errc::not_found:
    raise<state_conflict>(code);
  case errc::io_failure:
    raise<io_failure>(code);
  case errc::no_space:
    raise<out_of_space>(code);
  default:
    raise<connection_failure>(code);
  }
}

// The reason, from what opening a connection threw or how one ended.
[[nodiscard]] constexpr privacy_error reason_of(const unreachable& why) noexcept {
  if (why.domain == &core_detail::listed_domain<tls::connect_error>) {
    using enum tls::connect_error;
    switch (static_cast<tls::connect_error>(why.detail)) {
    case expired:
      return privacy_error::expired;
    case not_yet_valid:
      return privacy_error::not_yet_valid;
    case other_name:
      return privacy_error::other_name;
    case unknown_authority:
      return privacy_error::unknown_authority;
    case distrusted:
      return privacy_error::distrusted;
    case other_certificate:
      return privacy_error::other_certificate;
    case bad_certificate:
      return privacy_error::bad_certificate;
    case not_tls:
    case no_common_version:
    case broken:
      return privacy_error::not_tls;
    case refused:
    case cut_off:
      return privacy_error::refused;
    case clock_not_set:
      return privacy_error::clock_not_set;
    case no_random_numbers:
      return privacy_error::no_random_numbers;
    case no_memory:
      return privacy_error::no_memory;
    case timed_out:
    case no_authorities: // refused when over_tls is made, as the next three are
    case no_clock:
    case bad_name:
    case bad_fingerprint:
      break;
    }
    return privacy_error::nobody_answers;
  }
  if (why.domain == &x509::anchors_error_domain)
    return privacy_error::own_authorities;
  switch (why.code) {
  case errc::no_space:
  case errc::no_buffer_space:
    return privacy_error::no_memory;
  case errc::protocol_violation:
    return privacy_error::no_dns;
  case errc::connection_reset:
    return privacy_error::hung_up;
  default:
    return privacy_error::nobody_answers;
  }
}

} // namespace detail
} // namespace vtr::dns

// Why a web::client has no answer (vtr/web/client.hpp): one list for all the steps, from the
// address to the last byte. An answer that says no, a 404, is none of these.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::web {

// Each has its text below, which reads well behind the name of the host.
enum class error : std::uint8_t {
  // What the program asked for.
  bad_address,
  bad_method,
  bad_field,
  request_too_large,     // its address and fields are over 8 KiB
  exactly_without_https, // a client with `exactly` was asked for an http address
  body_too_short,        // it ended before the size that it had said
  // The way there.
  no_such_name,
  local_name, // one under .local, which nobody here answers
  names_silent,
  names_failed,
  nobody_answers,
  // The same way, where the network knows that it is this machine's own trouble.
  no_cable,
  no_address,
  no_name_server,
  not_running, // its net::run is over
  // Who answers there, over https.
  certificate_expired,
  certificate_not_yet_valid,
  certificate_for_another_name,
  certificate_from_nobody,
  certificate_distrusted,  // this system refuses it, or one above it, whoever signed it
  certificate_not_the_one, // that the client's `exactly` names
  certificate_refused,
  not_tls,
  no_common_tls,
  refused,
  broken_tls,
  // The answer.
  cut_off,
  maybe_done, // the connection failed when what is not to be sent twice was on its way
  timed_out,
  not_http,
  head_too_long, // with the 1xx heads before it
  too_long,      // over the limit that `text` was given
  // Where the server sent the client.
  too_many_redirects,
  insecure_redirect,
  bad_redirect,
  // This machine.
  no_authorities,
  no_clock,
  clock_not_set,
  no_random_numbers,
  no_memory,
};

constexpr error_list<error, 40> errors_of(error) noexcept {
  using enum error;
  return {"web",
          {{bad_address, "that is not a web address: it begins with http:// or https:// and a "
                         "host, and has no spaces"},
           {bad_method, "that is not a method that this client can send"},
           {bad_field, "a field of the request has a name or a value that cannot be sent, or is "
                       "the client's own to write"},
           {request_too_large, "the address and the fields of the request are over 8 KiB"},
           {exactly_without_https, "over http:// a server shows no certificate, and this client "
                                   "accepts one alone: ask by https://"},
           {body_too_short, "what was to be sent ended before the size that it had at first, so "
                            "the server did not get it whole"},
           {no_such_name, "there is no such name"},
           {local_name, "names under .local are found on the local network, by mDNS, which was "
                        "not asked"},
           {names_silent, "no name server answered"},
           {names_failed, "the name servers could not say, or none is set"},
           {nobody_answers, "nobody answers there"},
           {no_cable, "this machine has no link: no cable is plugged in, or its other end is off"},
           {no_address, "this machine has no address: nobody on its network gave it one"},
           {no_name_server, "this machine was not told of any name server"},
           {not_running, "this machine's network does not run: the program that net::run was "
                         "given has ended, or not begun"},
           {certificate_expired, "its certificate has expired"},
           {certificate_not_yet_valid, "its certificate is not valid yet"},
           {certificate_for_another_name, "its certificate is for another name"},
           {certificate_from_nobody, "its certificate is from nobody that is trusted here"},
           {certificate_distrusted, "its certificate, or one that vouches for it, is on this "
                                    "system's list of those not to trust"},
           {certificate_not_the_one, "its certificate is not the one that is expected of it"},
           {certificate_refused, "its certificate cannot be accepted"},
           {not_tls, "it does not speak https there"},
           {no_common_tls, "it does not speak TLS 1.3, or none of the ciphers known here"},
           {refused, "it refused the secure connection"},
           {broken_tls, "its secure connection is damaged or breaks the rules of TLS"},
           {cut_off, "it hung up before its answer was whole"},
           {maybe_done, "there is no answer, and it may have done what was asked, or not: look "
                        "there before you send it again"},
           {timed_out, "it took too long"},
           {not_http, "what it answered is not HTTP as this client understands it"},
           {head_too_long, "the head of its answer, with any that came before it, is over 16 KiB"},
           {too_long, "its answer is longer than the program takes"},
           {too_many_redirects, "it was one redirect after another, more than ten"},
           {insecure_redirect, "it redirects from https to http, which is not followed"},
           {bad_redirect, "it redirects to what is not a web address, or to one that is too long"},
           {no_authorities, "https needs the authorities to trust: this network knows none, and "
                            "the client's option `authorities` was not given"},
           {no_clock, "https needs the time, to check a certificate: this network does not know "
                      "it, and the client's option `clock` was not given"},
           {clock_not_set, "this machine's clock is not set, so no certificate can be checked"},
           {no_random_numbers, "this machine gives no random numbers"},
           {no_memory, "there is no memory or socket left for a request"}}};
}
constexpr errc to_errc(error code) noexcept {
  using enum error;
  switch (code) {
  case bad_address:
  case bad_method:
  case bad_field:
  case request_too_large:
  case exactly_without_https:
    return errc::invalid_argument;
  case no_such_name:
  case local_name:
  case no_authorities:
  case no_clock:
  case clock_not_set:
    return errc::not_found;
  case names_silent:
  case timed_out:
    return errc::timed_out;
  case names_failed:
  case nobody_answers:
    return errc::host_unreachable;
  case no_cable:
  case no_address:
  case no_name_server:
  case not_running:
    return errc::network_unreachable;
  case certificate_expired:
  case certificate_not_yet_valid:
  case certificate_for_another_name:
  case certificate_from_nobody:
  case certificate_distrusted:
  case certificate_not_the_one:
  case certificate_refused:
    return errc::authentication;
  case not_tls:
  case no_common_tls:
  case broken_tls:
  case not_http:
  case head_too_long:
  case too_many_redirects:
  case insecure_redirect:
  case bad_redirect:
    return errc::protocol_violation;
  case refused:
    return errc::connection_refused;
  case cut_off:
  case maybe_done:
    return errc::connection_reset;
  case no_random_numbers:
  case body_too_short:
    return errc::io_failure;
  case too_long:
    return errc::message_too_long;
  case no_memory:
    break;
  }
  return errc::no_space;
}

} // namespace vtr::web

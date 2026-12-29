// Why web::serve does not start with web::https (vtr/web/https.hpp), beside serve_error. No
// text has anything of the key in it.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::web {

// Each has its text below, for the person who started the program.
enum class https_error : std::uint8_t {
  key_foreign,       // state_conflict; nothing was written
  key_damaged,       // malformed_data; nothing was written
  bad_name,          // invalid_argument
  too_many_names,    // invalid_argument
  no_random_numbers, // io_failure
  // These five are about web::from_files and web::from_pem, each after a line that says more.
  no_credentials,     // state_conflict
  credentials_shut,   // io_failure
  key_open_to_others, // state_conflict
  bad_credentials,    // malformed_data
  certificate_ended,  // state_conflict
};

constexpr error_list<https_error, 10> errors_of(https_error) noexcept {
  using enum https_error;
  return {"web server",
          {{key_foreign, "what is kept where the server's key should be is something else, or from "
                         "a newer version of this program: name another place"},
           {key_damaged, "the server's kept key is damaged: put back a copy of it, or remove it, "
                         "and the server makes a new one that browsers ask about again"},
           {bad_name, "a name in web::called is neither a host name nor an address, so no "
                      "certificate can be made for it"},
           {too_many_names, "the names in web::called are too long together for one certificate"},
           {no_random_numbers, "this machine gives no random numbers, so there is no key"},
           {no_credentials, "a file with the server's certificate or key is missing: the line "
                            "before this says which"},
           {credentials_shut, "a file with the server's certificate or key cannot be read: the "
                              "lines before this say which, and what helps"},
           {key_open_to_others, "others on this machine can read or change the server's private "
                                "key: the line before this says what helps"},
           {bad_credentials, "the certificate or the key that this server was given cannot be "
                             "used: a line before this says which, and why"},
           {certificate_ended, "the certificate that this server was given has ended"}}};
}
constexpr errc to_errc(https_error code) noexcept {
  switch (code) {
  case https_error::key_foreign:
    return errc::exists;
  case https_error::key_damaged:
  case https_error::bad_credentials:
    return errc::malformed;
  case https_error::no_random_numbers:
  case https_error::credentials_shut:
    return errc::io_failure;
  case https_error::no_credentials:
    return errc::not_found;
  case https_error::key_open_to_others: // as secrets' errors about the same
  case https_error::certificate_ended:
    return errc::authentication;
  case https_error::bad_name:
  case https_error::too_many_names:
    break;
  }
  return errc::invalid_argument;
}

} // namespace vtr::web

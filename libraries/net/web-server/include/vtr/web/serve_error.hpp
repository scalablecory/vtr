// Why web::serve (vtr/web/serve.hpp) does not start. Once it serves, nothing that a client does
// is an error of the program's.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::web {

// Each has its text below, for the person who started the program. Which port it is stands in a
// line on the console before it.
enum class serve_error : std::uint8_t {
  port_taken,      // state_conflict
  port_refused,    // state_conflict: the system keeps it for others, as Linux does those under 1024
  bad_limits,      // invalid_argument: web::limits that are not valid()
  bad_times,       // invalid_argument: web::times that are not valid()
  no_name,         // invalid_argument: a text in web::called that no client can ask for
  bad_address,     // invalid_argument: a text for web::at that is no address and port
  no_such_address, // state_conflict: this machine has not the address in web::at
};

constexpr error_list<serve_error, 7> errors_of(serve_error) noexcept {
  using enum serve_error;
  return {
      "web server",
      {{port_taken, "the port is taken: end the program that has it. To change this program "
                    "instead, give it another port in its source: web::port{8081}"},
       {port_refused, "this system does not let the program serve on this port: ports under "
                      "1024 are often kept for programs with more rights, 8080 is not"},
       {bad_limits, "a limit in web::limits is zero, or a size there is too large (1 GiB is the "
                    "most, but for bodies)"},
       {bad_times, "a time in web::times is zero or less"},
       {no_name, "web::called takes names as house.example, without http://, a port or a path"},
       {bad_address, "where to serve is an address and a port, as 10.0.0.7:8443, [fd00::7]:8443, "
                     "or 0.0.0.0:8443 for every address of this machine"},
       {no_such_address, "this machine does not have the address on which it is to serve"}}};
}
constexpr errc to_errc(serve_error code) noexcept {
  switch (code) {
  case serve_error::port_taken:
    return errc::address_in_use;
  case serve_error::port_refused:
  case serve_error::no_such_address:
    return errc::address_unavailable;
  case serve_error::bad_limits:
  case serve_error::bad_times:
  case serve_error::no_name:
  case serve_error::bad_address:
    break;
  }
  return errc::invalid_argument;
}

} // namespace vtr::web

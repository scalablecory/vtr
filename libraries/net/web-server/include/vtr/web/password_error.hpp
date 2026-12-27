// Why web::serve does not start with web::password (vtr/web/password.hpp), beside serve_error. No
// text has anything of the password in it.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::web {

// Each has its text below, for the person who started the program.
enum class password_error : std::uint8_t {
  not_a_password,    // malformed_data; nothing was written
  no_random_numbers, // io_failure
};

constexpr error_list<password_error, 2> errors_of(password_error) noexcept {
  using enum password_error;
  return {"web server",
          {{not_a_password, "what is kept where the server's password should be is not one that "
                            "it made: name another place, or remove it, and the server makes a "
                            "new password"},
           {no_random_numbers, "this machine gives no random numbers, so there is no password"}}};
}
constexpr errc to_errc(password_error code) noexcept {
  return code == password_error::no_random_numbers ? errc::io_failure : errc::malformed;
}

} // namespace vtr::web

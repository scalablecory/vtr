// Why web::serve (vtr/web/serve.hpp) does not start under net::run_on_every_core, beside what
// serve_error.hpp has. A program on one core links none of it.
#pragma once

#include <cstdint>
#include <vtr/core/failure.hpp>

namespace vtr::web {

// Each is an invalid_argument. The type of the object stands in a line on the console before it.
enum class cores_error : std::uint8_t {
  made_on_each,     // an object that the handlers change is no argument of net::run_on_every_core
  not_alike,        // the web::serve of another core at this port has other options
  h3_port_too_high, // web::h3 from port 49152 on, on several cores without an operating system
};

constexpr error_list<cores_error, 3> errors_of(cores_error) noexcept {
  using enum cores_error;
  return {"web server on every core",
          {{made_on_each,
            "the handlers change an object that net::run_on_every_core was not given, so each core "
            "may have another one. Give it there, behind the program: a sync::guarded for all "
            "cores, a global one too, or net::one_each if each is to have its own"},
           {not_alike, "the cores serve this port in different ways: web::https, its names and "
                       "web::password are the same on all. For another server there, end this one "
                       "with net.core().end_all(), let net::run_on_every_core return, and call it "
                       "again"},
           {h3_port_too_high, "a machine without an operating system gives all clients of a port "
                              "from 49152 on to one core. Give web::h3 a lower one, as 443 or "
                              "8443"}}};
}

} // namespace vtr::web

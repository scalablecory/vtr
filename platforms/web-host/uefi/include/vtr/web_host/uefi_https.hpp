// HTTPS on the UEFI web host (decision 0103): the TLS server on the machine, its DRBG from
// the platform's entropy (RDSEED/RDRAND, RNDR) and its clock the time since power-on (the
// image has no wall clock; tickets are off, so the server reads it for nothing a client
// sees); and the route-table service set that serves one table on port 80 and on HTTPS
// (`https_route_services`, what `web::run<Api>(web::https{...}, state...)` runs). An image
// that does not ask for HTTPS includes none of this.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_routes.hpp>

namespace vtr::web::uefi_host {

// The image's TLS server over `credentials` (which must live as the image), its connections'
// frames from `Frames`; built at the first call, panicking when the entropy fails or the key
// is not the leaf's (web_host::https_server). Called once per image.
template <class Frames = alloc::default_pool>
web_host::https_server<net::legacy::tcp_listener, Frames>&
https_server_for(machine& running, const tls_credentials& credentials) noexcept {
  // The DRBG reseeds from the source, and the server reads the clock: both live as the image.
  static platform::entropy entropy;
  static web_host::uptime_clock<exec::executor> clock{&running.ex}; // since power-on
  static web_host::https_server<net::legacy::tcp_listener, Frames> server(
      credentials, random::entropy_ref(entropy), tls::clock_ref(clock));
  return server;
}

// `Api` over `State...` on port 80 and on `https::port`, one router and one budget: the
// service set `run` gives the machine for an application that asks for HTTPS.
template <class Api, class... State>
class https_route_services {
public:
  using application_type = web_host::application<Api, fetcher, State...>;
  // The budget's connections over both listeners, and as many again for the two accept
  // backlogs and connections closing after the budget refused them (as examples/web-app's
  // native_limits).
  static constexpr net::stack_limits stack_limits = [] {
    net::stack_limits limits = default_limits;
    limits.connections = web_host::max_connections + 16;
    return limits;
  }();

  // `secure.credentials` must live as the image.
  template <class... Args>
  https_route_services(machine& running, const https& secure, Args&&... state)
      : machine_(&running), app_(fetcher_of(running), std::forward<Args>(state)...),
        listener_(listen_or_panic(running.stack, 80)),
        secure_listener_(listen_or_panic(running.stack, secure.port)),
        server_(&https_server_for(running, secure.credentials)) {}

  // Both accept loops, until `stop`.
  vtr::task<void> run(io::cancel_token stop) {
    static const http::server_config cfg = web_host::server_config();
    co_await server_->serve(listener_, secure_listener_, machine_->ex, machine_->ex, conn_pool(),
                            resp_pool(), app_.handler(), cfg, stats_, stop, vtr::default_frames);
  }

private:
  static fetcher* fetcher_of(machine& running) noexcept {
    if constexpr (application_type::fetches)
      return &fetcher_for(running);
    else {
      (void)running;
      return nullptr;
    }
  }

  machine* machine_;
  application_type app_;
  net::legacy::tcp_listener listener_;        // port 80
  net::legacy::tcp_listener secure_listener_; // https::port
  web_host::https_server<net::legacy::tcp_listener>* server_;
  http::server_stats stats_{};
};

} // namespace vtr::web::uefi_host

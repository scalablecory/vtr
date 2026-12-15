// HTTPS on the UEFI web host (decision 0103): the TLS server on the machine, its DRBG from
// the platform's entropy (RDSEED/RDRAND, RNDR) and its clock the time since power-on (the
// image has no wall clock; tickets are off, so the server reads it for nothing a client
// sees); and the service set's part for web::https, which serves the set's handler on port
// 80 and on HTTPS (what `web::run<Api>(web::https{...}, state...)` runs, decision 0104). An
// image that does not ask for HTTPS includes none of this.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web::uefi_host {

// The image's TLS server over `credentials` (which must live as the image), its connections'
// frames from `Frames`, its handshakes reported to `Reports`; built at the first call,
// panicking when the entropy fails or the key is not the leaf's (web_host::https_server).
// Called once per image.
template <class Frames = alloc::default_pool, class Reports = web_host::no_reports,
          class Listener = net::legacy::tcp_listener>
web_host::https_server<Listener, Frames, Reports>&
https_server_for(machine& running, const tls_credentials& credentials) noexcept {
  // The DRBG reseeds from the source, and the server reads the clock: both live as the image.
  static platform::entropy entropy;
  static web_host::uptime_clock<exec::executor> clock{&running.ex}; // since power-on
  static web_host::https_server<Listener, Frames, Reports> server(
      credentials, random::entropy_ref(entropy), tls::clock_ref(clock));
  return server;
}

// The HTTPS part of a service set (<vtr/web_host/uefi_services.hpp>): the listener on
// `https::port` and the image's TLS server, which serves the set's handler on port 80 and on
// that port, one router and one budget. With web::mdns in the set, the leaf must cover
// `<name>.local` (a panic at start otherwise).
template <class Context>
class option_part<https, Context> {
public:
  using reports_type = reports_of<Context>;
  using listener_type = typename Context::listener_type; // both families with web::ipv6
  using server_type =
      web_host::https_server<listener_type, typename Context::frames_type, reports_type>;

  // The option's credentials must live as the image (run's argument does).
  explicit option_part(const Context& context)
      : machine_(&context.running), frames_(&context.frames),
        listener_(Context::listen(context.running.stack, context.template option<https>().port)),
        server_(&https_server_for<typename Context::frames_type, reports_type, listener_type>(
            context.running, context.template option<https>().credentials)) {
    if constexpr (Context::template has<mdns>)
      web_host::require_leaf_covers(context.template option<https>().credentials,
                                    context.template option<mdns>().name);
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // Where the handshakes are reported (the set, with web::event_log).
  void report_to(const reports_type& reports) noexcept
    requires web_host::reports_anything<reports_type>
  {
    server_->report_to(reports);
  }

  // Both accept loops (`plain` on port 80), until `stop`.
  template <class Handler>
  vtr::task<void> serve(listener_type& plain, Handler& handler, const http::server_config& cfg,
                        http::server_stats& stats, io::cancel_token stop) {
    return server_->serve(plain, listener_, machine_->ex, machine_->ex, conn_pool(), resp_pool(),
                          handler, cfg, stats, stop, *frames_);
  }

  // The TLS server, for its counters (report) and budget.
  [[nodiscard]] const server_type& server() const noexcept { return *server_; }

private:
  machine* machine_;
  typename Context::frames_type* frames_;
  listener_type listener_; // https::port
  server_type* server_;
};

} // namespace vtr::web::uefi_host

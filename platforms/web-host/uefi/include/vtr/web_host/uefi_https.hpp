// HTTPS on the UEFI web host (decision 0103): the TLS server on the machine, its DRBG from
// the platform's entropy (RDSEED/RDRAND, RNDR) and its clock the time since power-on (the
// image has no wall clock; tickets are off, so the server reads it for nothing a client
// sees); and the service set's part for web::https, which serves the set's handler on port
// 80 and on HTTPS (what `web::run<Api>(web::https{...}, state...)` runs, decision 0104). An
// image that does not ask for HTTPS includes none of this.
//
// Without credentials (`web::https{}`, https<self_signed_credentials>) the part makes the host's
// key and a self-signed certificate at start (web_host::self_signed: the mDNS name with web::mdns,
// no address yet) and reissues it after each lease bound or given up (address_changed; with
// web::ipv6 after each change of the usable IPv6 addresses too, which it names) and after a
// conflict renamed the mDNS name (named, which the set connects to the mDNS part), each time
// printing the certificate's fingerprint and the key's pin on the console. Given credentials
// (https<tls_credentials>) none of that is compiled. With web::h2 in the set the server offers
// HTTP/2 by ALPN (<vtr/web_host/https_h2.hpp>); with web::h3 the part serves HTTP/3 on UDP at
// the HTTPS port too (<vtr/web_host/host_h3.hpp>), and the TCP ports announce it by Alt-Svc;
// with web::h2 and no web::h3, port 80 announces HTTP/2 (web_host::serve_announcing_h2).
#pragma once

#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/web_host/alt_svc.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/self_signed.hpp>
#include <vtr/web_host/uefi.hpp>
#include <vtr/web_host/uefi_services.hpp>

namespace vtr::web {
struct h2; // <vtr/web/h2.hpp>
struct h3; // <vtr/web/h3.hpp>
} // namespace vtr::web

namespace vtr::web::uefi_host {

// The HTTPS part's HTTP/3 side without web::h3: nothing.
struct no_h3_side {};
// The HTTPS part's HTTP/3 side for a set over `Context`: no_h3_side, unless the set has
// web::h3, whose part (<vtr/web_host/host_h3.hpp>) specializes this.
template <class Context, bool H3 = Context::template has<web::h3>>
struct h3_side_of {
  using type = no_h3_side;
  static no_h3_side make(const Context&, const tls_credentials&) noexcept { return {}; }
};

// The image's entropy source (the DRBGs reseed from it): one per image.
inline platform::entropy& image_entropy() noexcept {
  static platform::entropy entropy;
  return entropy;
}

// The image's TLS server over `credentials` (which must live as the image), its connections'
// frames from `Frames`, its handshakes reported to `Reports`, the versions over TLS
// `Versions` (web_host::tls_versions), its listeners `Listener` (dual-stack with
// web::ipv6), its TLS provider `Provider` (web_host::tls_provider_for); built at the first
// call, panicking when the entropy fails or the key is not the leaf's
// (web_host::https_server). Called once per image.
template <class Frames = alloc::default_pool, class Reports = web_host::no_reports,
          class Versions = web_host::h1_only, class Listener = net::legacy::tcp_listener,
          class Provider = web_host::tls_provider>
web_host::https_server<Listener, Frames, Reports, Versions, Provider>&
https_server_for(machine& running, const tls_credentials& credentials) noexcept {
  // The server reads the clock: it lives as the image.
  static web_host::uptime_clock<exec::executor> clock{&running.ex}; // since power-on
  static web_host::https_server<Listener, Frames, Reports, Versions, Provider> server(
      credentials, random::entropy_ref(image_entropy()), tls::clock_ref(clock));
  return server;
}

// The image's self-signed identity, naming `label` (or none); made at the first call.
inline web_host::self_signed& self_signed_for(const char* label) noexcept {
  static web_host::self_signed identity(random::entropy_ref(image_entropy()), label);
  return identity;
}

// Prints the identity's fingerprint and pin (the header comment), each on a line of its own
// (the console's print has no precision: the text goes out by write).
inline void print_identity(const web_host::self_signed& identity) noexcept {
  const auto fingerprint = identity.fingerprint();
  const auto pin = identity.pin();
  platform::write("certificate: self-signed, sha256 fingerprint ");
  platform::write(fingerprint.data(), fingerprint.size());
  platform::write("\ncertificate: key pin ");
  platform::write(pin.data(), pin.size());
  platform::write("\n");
}

// The HTTPS part of a service set (<vtr/web_host/uefi_services.hpp>): the listener on
// `https::port` and the image's TLS server, which serves the set's handler on port 80 and on
// that port, one router and one budget. With web::mdns in the set, a given leaf must cover
// `<name>.local` (a panic at start otherwise); a self-signed one names it. Given credentials
// (https<tls_credentials>), the part holds and calls nothing of the self-signed identity.
template <class Credentials, class Context>
class option_part<https<Credentials>, Context> {
public:
  using option_type = https<Credentials>;
  static constexpr bool self_signed = option_type::self_signed;
  using reports_type = reports_of<Context>;
  using listener_type = typename Context::listener_type; // both families with web::ipv6
  using versions_type = typename web_host::tls_versions<Context::template has<web::h2>>::type;
  static constexpr bool h3 = Context::template has<web::h3>;
  using provider_type = web_host::tls_provider_for<h3>; // shared with QUIC's with web::h3
  using server_type = web_host::https_server<listener_type, typename Context::frames_type,
                                             reports_type, versions_type, provider_type>;
  using h3_type = typename h3_side_of<Context>::type; // with web::h3: the image's h3_side

  // The option's credentials must live as the image (run's argument does).
  explicit option_part(const Context& context)
      : machine_(&context.running), frames_(&context.frames),
        listener_(
            Context::listen(context.running.stack, context.template option<option_type>().port)),
        identity_(identity_of(context)),
        server_(&https_server_for<typename Context::frames_type, reports_type, versions_type,
                                  listener_type, provider_type>(
            context.running, credentials_of(context, identity_))),
        h3_(h3_side_of<Context>::make(context, credentials_of(context, identity_))) {
    server_->limit_connections(context.connections);
    if constexpr (self_signed)
      print_identity(*identity_);
    else if constexpr (Context::template has<mdns>)
      web_host::require_leaf_covers(context.template option<option_type>().credentials,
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

  // Both accept loops (`plain` on port 80), and with web::h3 HTTP/3's, until `stop`.
  template <class Handler>
  vtr::task<void> serve(listener_type& plain, Handler& handler, const http::server_config& cfg,
                        http::server_stats& stats, io::cancel_token stop) {
    if constexpr (h3)
      return h3_->serve(*server_, plain, listener_, machine_->ex, machine_->ex, conn_pool(),
                        resp_pool(), handler, cfg, stats, stop, *frames_, arena_memory());
    else if constexpr (Context::template has<web::h2>)
      return web_host::serve_announcing_h2(*server_, plain, listener_, machine_->ex, machine_->ex,
                                           conn_pool(), resp_pool(), handler, cfg, stats, stop,
                                           *frames_, arena_memory());
    else
      return server_->serve(plain, listener_, machine_->ex, machine_->ex, conn_pool(), resp_pool(),
                            handler, cfg, stats, stop, *frames_, arena_memory());
  }
  // With web::h3 and web::metrics: the datagrams' pool, among /metrics' memory gauges.
  template <class Registry>
  void list_pools(Registry& registry) const noexcept
    requires h3
  {
    registry.add("h3 datagrams", h3_->datagrams);
  }
  // With web::h3: its side (the service's counters, the UDP socket, the datagrams' pool).
  [[nodiscard]] const auto& h3_part() const noexcept
    requires h3
  {
    return *h3_;
  }

  // The host's hook after a lease is bound or given up (and with web::ipv6 after each
  // change of the usable IPv6 addresses): the self-signed certificate is reissued naming the
  // addresses now (or none), between tasks on the host's core.
  void address_changed() noexcept
    requires self_signed
  {
    const io::ipv4_address address = machine_->stack.interface().address;
    if constexpr (Context::template has<ipv6>) {
      if (view_ != nullptr) {
        identity_->issue(std::span(&address, 1), view_->usable());
        print_identity(*identity_);
        return;
      }
    }
    identity_->issue(std::span(&address, 1));
    print_identity(*identity_);
  }
  // With web::ipv6 and no credentials: where the usable IPv6 addresses are (the set, once
  // every part is built), and the hook after they change.
  void use_ipv6(const web_host::ipv6_view& view) noexcept
    requires(self_signed && Context::template has<ipv6>)
  {
    view_ = &view;
  }
  void ipv6_changed() noexcept
    requires(self_signed && Context::template has<ipv6>)
  {
    address_changed();
  }
  // With web::mdns and no credentials, the mDNS part's name watch (the set points it here):
  // `label` is the name answered for, and when a conflict changed it (RFC 6762 9) the
  // certificate is reissued naming it, as address_changed does.
  static void named(void* part, const char* label) noexcept
    requires(self_signed && Context::template has<mdns>)
  {
    auto* self = static_cast<option_part*>(part);
    if (self->identity_->rename(label))
      self->address_changed();
  }

  // Points the application's web::tls_identity, if it has one, at the identity (the set
  // calls it once the application is built); given credentials, at none.
  template <class App>
  void connect(App& app) const noexcept {
    web_host::connect_identity(app, identity());
  }

  // The TLS server, for its counters (report) and budget.
  [[nodiscard]] const server_type& server() const noexcept { return *server_; }
  // The self-signed identity, or null when the option gave credentials.
  [[nodiscard]] const web_host::self_signed* identity() const noexcept {
    if constexpr (self_signed)
      return identity_;
    else
      return nullptr;
  }

private:
  struct no_identity {};
  using identity_type = std::conditional_t<self_signed, web_host::self_signed*, no_identity>;
  static identity_type identity_of(const Context& context) noexcept {
    if constexpr (!self_signed) {
      (void)context;
      return {};
    } else if constexpr (Context::template has<mdns>)
      return &self_signed_for(context.template option<mdns>().name);
    else
      return &self_signed_for(nullptr);
  }
  static tls_credentials credentials_of(const Context& context, identity_type identity) noexcept {
    if constexpr (self_signed) {
      (void)context;
      return identity->credentials();
    } else {
      (void)identity;
      return context.template option<option_type>().credentials;
    }
  }

  machine* machine_;
  typename Context::frames_type* frames_;
  listener_type listener_; // https::port
  // The image's self-signed identity; nothing with given credentials.
  [[no_unique_address]] identity_type identity_;
  server_type* server_;
  // With web::h3: the image's HTTP/3 side (a pointer to its static), bound at https::port.
  [[no_unique_address]] h3_type h3_;
  struct no_view {};
  // With web::ipv6 and no credentials: the IPv6 part's view, set by use_ipv6.
  [[no_unique_address]] std::conditional_t<self_signed && Context::template has<ipv6>,
                                           const web_host::ipv6_view*, no_view> view_{};
};

} // namespace vtr::web::uefi_host

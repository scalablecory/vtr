// The simulated host's part for web::https (decision 0103), which <vtr/web/https.hpp>
// includes: the listener on `https::port` and the TLS server (web_host::https_server), its
// DRBG from a source seeded by the environment's seed and its clock the executor's time,
// serving the table on the environment's port and on HTTPS, one router and one budget, each
// handshake reported to the event log with web::event_log. With web::mdns in the set, a
// given leaf must cover `<name>.local` (a panic otherwise). Without credentials the part
// makes a self-signed identity from another source seeded likewise, naming the mDNS name and
// the stack's address when `run` is called (the environment's `identity`), with web::ipv6
// reissued naming the usable IPv6 addresses too after each change, and with web::mdns
// reissued naming the label a conflict made the responder take (named). With web::h2 in
// the set the server offers HTTP/2 by ALPN, and without web::h3 announces it on the
// environment's port by Alt-Svc (web_host::serve_announcing_h2).
#pragma once

#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/web/app.hpp>
#include <vtr/web_host/alt_svc.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/self_signed.hpp>

namespace vtr::web {

struct mdns; // <vtr/web/mdns.hpp>

namespace sim_host {

// The HTTPS part's HTTP/3 side without web::h3: nothing, built from what the part builds
// a side from (the context and the part).
struct no_h3_side {
  template <class Context, class Part>
  no_h3_side(const Context&, const Part&) noexcept {}
};
// The HTTPS part's HTTP/3 side for a set over `Context`: no_h3_side, unless the set has
// web::h3, whose part (<vtr/web_host/host_h3.hpp>) specializes this. Built in place (a
// [[no_unique_address]] member is never a copy's elided target).
template <class Context, bool H3 = Context::template has<web::h3>>
struct h3_side_of {
  using type = no_h3_side;
};

// The HTTPS part of the set over `Context` (<vtr/web/app.hpp>). Given credentials
// (https<tls_credentials>) it holds and calls nothing of the self-signed identity.
template <class Credentials, class Context>
class option_part<https<Credentials>, Context> {
public:
  using option_type = https<Credentials>;
  static constexpr bool self_signed = option_type::self_signed;
  using reports_type = reports_of<Context>;
  using listener_type = typename Context::listener_type; // both families with web::ipv6
  using versions_type = typename web_host::tls_versions<Context::template has<web::h2>>::type;
  static constexpr bool h3 = Context::template has<web::h3>;
  using server_type = web_host::https_server<listener_type, alloc::default_pool, reports_type,
                                             versions_type, web_host::tls_provider_for<h3>>;
  using h3_type = typename h3_side_of<Context>::type; // with web::h3: web_host::h3_side

  // The option's credentials must outlive the environment.
  explicit option_part(const Context& context)
      : env_(&context.env),
        entropy_(context.env.seed.k0 ^ context.env.seed.k1 ^ 0x68747470735f6472ull),
        identity_(context), clock_{context.env.ex},
        server_(credentials_of(context), random::entropy_ref(entropy_), tls::clock_ref(clock_)),
        h3_(context, *this) {
    if constexpr (!self_signed && Context::template has<mdns>)
      web_host::require_leaf_covers(context.template option<option_type>().credentials,
                                    context.template option<mdns>().name);
    auto listener =
        Context::listen(*context.env.stack, context.template option<option_type>().port);
    if (listener)
      listener_.emplace(std::move(*listener));
    server_.limit_connections(context.connections);
    context.env.https = &server_.stats();
    context.env.https_budget = &server_.budget();
    if constexpr (Context::template has<web::h2>)
      context.env.h2 = &server_.versions().stats;
    context.env.identity = identity();
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // Where the handshakes are reported (the set, with web::event_log).
  void report_to(const reports_type& reports) noexcept
    requires web_host::reports_anything<reports_type>
  {
    server_.report_to(reports);
  }

  // Whether the HTTPS port could be listened on, and with web::h3 bound on UDP (start
  // returns 1 otherwise).
  [[nodiscard]] bool listening() const noexcept {
    if constexpr (h3)
      return listener_.has_value() && h3_.socket.has_value();
    else
      return listener_.has_value();
  }

  // Points the application's web::tls_identity, if it has one, at the identity (none with
  // given credentials).
  template <class App>
  void connect(App& app) const noexcept {
    web_host::connect_identity(app, identity());
  }

  // Both accept loops (`plain` on the environment's port), owning the plain listener: both
  // close when the server stops.
  template <class Router>
  vtr::task<void> serve(listener_type plain, buffer_pool& conn_pool, buffer_pool& resp_pool,
                        Router& router, const http::server_config& cfg, http::server_stats& stats,
                        alloc::arena_memory& memory) {
    if constexpr (h3) {
      co_await h3_.serve(server_, plain, *listener_, *env_->ex, *env_->ex, conn_pool, resp_pool,
                         router, cfg, stats, env_->stop, vtr::default_frames, memory);
      h3_.socket.reset();
    } else if constexpr (Context::template has<web::h2>) {
      co_await web_host::serve_announcing_h2(server_, plain, *listener_, *env_->ex, *env_->ex,
                                             conn_pool, resp_pool, router, cfg, stats, env_->stop,
                                             vtr::default_frames, memory);
    } else {
      co_await server_.serve(plain, *listener_, *env_->ex, *env_->ex, conn_pool, resp_pool, router,
                             cfg, stats, env_->stop, vtr::default_frames, memory);
    }
    listener_.reset(); // closed while the stack is there: the environment goes after it
  }

  // The TLS server, for its counters.
  [[nodiscard]] const server_type& server() const noexcept { return server_; }
  // With web::h3 and web::metrics: the datagrams' pool, among /metrics' memory gauges.
  template <class Registry>
  void list_pools(Registry& registry) noexcept
    requires h3
  {
    registry.add("h3 datagrams", h3_.datagrams);
  }
  // With web::h3: its side (the service's counters, the UDP socket, the datagrams' pool).
  [[nodiscard]] h3_type& h3_part() noexcept
    requires h3
  {
    return h3_;
  }
  [[nodiscard]] const h3_type& h3_part() const noexcept
    requires h3
  {
    return h3_;
  }

  // With web::ipv6 and no credentials: where the usable IPv6 addresses are (the set, once
  // every part is built), and the hook after they change, which reissues the self-signed
  // certificate naming the stack's IPv4 address and them.
  void use_ipv6(const web_host::ipv6_view& view) noexcept
    requires(self_signed && Context::template has<ipv6>)
  {
    view_ = &view;
  }
  void ipv6_changed() noexcept
    requires(self_signed && Context::template has<ipv6>)
  {
    if (view_ != nullptr)
      reissue();
  }
  // With web::mdns and no credentials, the mDNS part's name watch (the set points it here):
  // `label` is the name answered for, and when a conflict changed it (RFC 6762 9) the
  // certificate is reissued naming it and the addresses it named.
  static void named(void* part, const char* label) noexcept
    requires(self_signed && Context::template has<mdns>)
  {
    auto* self = static_cast<option_part*>(part);
    if (self->identity_.identity.rename(label))
      self->reissue();
  }

  // The self-signed identity, or null when the option gave credentials.
  [[nodiscard]] const web_host::self_signed* identity() const noexcept {
    if constexpr (self_signed)
      return &identity_.identity;
    else
      return nullptr;
  }

private:
  struct no_view {};
  struct no_identity {
    explicit no_identity(const Context&) noexcept {}
  };
  // The self-signed identity, from a source of its own seeded from the environment's seed
  // (which it reseeds from, so it lives as long), naming web::mdns's label, issued at once
  // naming the stack's address.
  struct made_identity {
    explicit made_identity(const Context& context) noexcept
        : entropy(context.env.seed.k0 ^ context.env.seed.k1 ^ 0x73656c667369676eull),
          identity(random::entropy_ref(entropy), label_of(context)) {
      const io::ipv4_address address = context.env.stack->interface().address;
      identity.issue(std::span(&address, 1));
    }
    static const char* label_of(const Context& context) noexcept {
      if constexpr (Context::template has<mdns>)
        return context.template option<mdns>().name;
      else {
        (void)context;
        return nullptr;
      }
    }
    random::seeded_source entropy;
    web_host::self_signed identity;
  };
  using identity_type = std::conditional_t<self_signed, made_identity, no_identity>;
  // Issues the self-signed certificate again naming the stack's IPv4 address, and with
  // web::ipv6 the usable IPv6 addresses once the view is set.
  void reissue() noexcept
    requires self_signed
  {
    const io::ipv4_address address = env_->stack->interface().address;
    if constexpr (Context::template has<ipv6>) {
      if (view_ != nullptr) {
        identity_.identity.issue(std::span(&address, 1), view_->usable());
        return;
      }
    }
    identity_.identity.issue(std::span(&address, 1));
  }
  // The option's credentials, or the self-signed identity's.
  tls_credentials credentials_of(const Context& context) const noexcept {
    if constexpr (self_signed) {
      (void)context;
      return identity_.identity.credentials();
    } else {
      return context.template option<option_type>().credentials;
    }
  }

  environment* env_;
  random::seeded_source entropy_; // the DRBG's, reseeds included
  // Without credentials, the self-signed identity (before server_, which serves it).
  [[no_unique_address]] identity_type identity_;
  web_host::uptime_clock<exec::executor> clock_;
  server_type server_;
  // With web::h3: the HTTP/3 side (web_host::h3_side), its socket bound when built.
  [[no_unique_address]] h3_type h3_;
  std::optional<listener_type> listener_; // https::port, from the constructor
  // With web::ipv6 and no credentials: the IPv6 part's view, set by use_ipv6.
  [[no_unique_address]] std::conditional_t<self_signed && Context::template has<ipv6>,
                                           const web_host::ipv6_view*, no_view> view_{};
};

} // namespace sim_host

} // namespace vtr::web

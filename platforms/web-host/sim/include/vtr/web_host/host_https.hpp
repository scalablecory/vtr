// The simulated host's part for web::https (decision 0103), which <vtr/web/https.hpp>
// includes: the listener on `https::port` and the TLS server (web_host::https_server), its
// DRBG from a source seeded by the environment's seed and its clock the executor's time,
// serving the table on the environment's port and on HTTPS, one router and one budget, each
// handshake reported to the event log with web::event_log. With web::mdns in the set, a
// given leaf must cover `<name>.local` (a panic otherwise). Without credentials the part
// makes a self-signed identity from another source seeded likewise, naming the mDNS name and
// the stack's address when `run` is called (the environment's `identity`), and with web::ipv6
// reissued naming the usable IPv6 addresses too after each change. With web::h2 in
// the set the server offers HTTP/2 by ALPN.
#pragma once

#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/web/app.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/self_signed.hpp>

namespace vtr::web {

struct mdns; // <vtr/web/mdns.hpp>

namespace sim_host {

// The HTTPS part of the set over `Context` (<vtr/web/app.hpp>).
template <class Context>
class option_part<https, Context> {
public:
  using reports_type = reports_of<Context>;
  using listener_type = typename Context::listener_type; // both families with web::ipv6
  using versions_type = typename web_host::tls_versions<Context::template has<web::h2>>::type;
  using server_type =
      web_host::https_server<listener_type, alloc::default_pool, reports_type, versions_type>;

  // The option's credentials must outlive the environment.
  explicit option_part(const Context& context)
      : env_(&context.env),
        entropy_(context.env.seed.k0 ^ context.env.seed.k1 ^ 0x68747470735f6472ull),
        identity_entropy_(context.env.seed.k0 ^ context.env.seed.k1 ^ 0x73656c667369676eull),
        clock_{context.env.ex}, server_(credentials_of(context, identity_entropy_, identity_),
                                        random::entropy_ref(entropy_), tls::clock_ref(clock_)) {
    if constexpr (Context::template has<mdns>) {
      if (!identity_)
        web_host::require_leaf_covers(*context.template option<https>().credentials,
                                      context.template option<mdns>().name);
    }
    auto listener = Context::listen(*context.env.stack, context.template option<https>().port);
    if (listener)
      listener_.emplace(std::move(*listener));
    context.env.https = &server_.stats();
    context.env.https_budget = &server_.budget();
    if constexpr (Context::template has<web::h2>)
      context.env.h2_buffers = &server_.versions().buffers.stats();
    context.env.identity = identity_ ? &*identity_ : nullptr;
  }
  option_part(const option_part&) = delete;
  option_part& operator=(const option_part&) = delete;

  // Where the handshakes are reported (the set, with web::event_log).
  void report_to(const reports_type& reports) noexcept
    requires web_host::reports_anything<reports_type>
  {
    server_.report_to(reports);
  }

  // Whether the HTTPS port could be listened on (start returns 1 otherwise).
  [[nodiscard]] bool listening() const noexcept { return listener_.has_value(); }

  // Points the application's web::tls_identity, if it has one, at the identity.
  template <class App>
  void connect(App& app) const noexcept {
    web_host::connect_identity(app, identity_ ? &*identity_ : nullptr);
  }

  // Both accept loops (`plain` on the environment's port), owning the plain listener: both
  // close when the server stops.
  template <class Router>
  vtr::task<void> serve(listener_type plain, buffer_pool& conn_pool, buffer_pool& resp_pool,
                        Router& router, const http::server_config& cfg, http::server_stats& stats) {
    co_await server_.serve(plain, *listener_, *env_->ex, *env_->ex, conn_pool, resp_pool, router,
                           cfg, stats, env_->stop, vtr::default_frames);
    listener_.reset(); // closed while the stack is there: the environment goes after it
  }

  // The TLS server, for its counters.
  [[nodiscard]] const server_type& server() const noexcept { return server_; }

  // With web::ipv6: where the usable IPv6 addresses are (the set, once every part is
  // built), and the hook after they change, which reissues a self-signed certificate naming
  // the stack's IPv4 address and them.
  void use_ipv6(const web_host::ipv6_view& view) noexcept
    requires Context::template
  has<ipv6> {
    view_ = &view;
  }
  void ipv6_changed() noexcept
    requires Context::template
  has<ipv6> {
    if (!identity_ || view_ == nullptr)
      return;
    const io::ipv4_address address = env_->stack->interface().address;
    identity_->issue(std::span(&address, 1), view_->usable());
  }

private:
  struct no_view {};
  // The option's credentials, or, without them, a self-signed identity's made into
  // `identity` from `entropy`.
  static tls_credentials credentials_of(const Context& context, random::seeded_source& entropy,
                                        std::optional<web_host::self_signed>& identity) {
    if (context.template option<https>().credentials)
      return *context.template option<https>().credentials;
    const char* label = nullptr;
    if constexpr (Context::template has<mdns>)
      label = context.template option<mdns>().name;
    identity.emplace(random::entropy_ref(entropy), label);
    const io::ipv4_address address = context.env.stack->interface().address;
    identity->issue(std::span(&address, 1));
    return identity->credentials();
  }

  environment* env_;
  random::seeded_source entropy_;                   // the DRBG's, reseeds included
  random::seeded_source identity_entropy_;          // the self-signed key's DRBG's
  std::optional<web_host::self_signed> identity_{}; // without credentials; before server_
  web_host::uptime_clock<exec::executor> clock_;
  server_type server_;
  std::optional<listener_type> listener_; // https::port, from the constructor
  // With web::ipv6: the IPv6 part's view, set by use_ipv6.
  [[no_unique_address]] std::conditional_t<Context::template has<ipv6>, const web_host::ipv6_view*,
                                           no_view> view_{};
};

} // namespace sim_host

} // namespace vtr::web

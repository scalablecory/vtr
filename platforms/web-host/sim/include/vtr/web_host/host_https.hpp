// The simulated host's part for web::https (decision 0103), which <vtr/web/https.hpp>
// includes: the listener on `https::port` and the TLS server (web_host::https_server), its
// DRBG from a source seeded by the environment's seed and its clock the executor's time,
// serving the table on the environment's port and on HTTPS, one router and one budget, each
// handshake reported to the event log with web::event_log. With web::mdns in the set, the
// leaf must cover `<name>.local` (a panic otherwise).
#pragma once

#include <optional>
#include <utility>
#include <vtr/web/app.hpp>
#include <vtr/web_host/https.hpp>

namespace vtr::web {

struct mdns; // <vtr/web/mdns.hpp>

namespace sim_host {

// The HTTPS part of the set over `Context` (<vtr/web/app.hpp>).
template <class Context>
class option_part<https, Context> {
public:
  using reports_type = reports_of<Context>;
  using listener_type = typename Context::listener_type; // both families with web::ipv6
  using server_type = web_host::https_server<listener_type, alloc::default_pool, reports_type>;

  // The option's credentials must outlive the environment.
  explicit option_part(const Context& context)
      : env_(&context.env),
        entropy_(context.env.seed.k0 ^ context.env.seed.k1 ^ 0x68747470735f6472ull),
        clock_{context.env.ex}, server_(context.template option<https>().credentials,
                                        random::entropy_ref(entropy_), tls::clock_ref(clock_)) {
    if constexpr (Context::template has<mdns>)
      web_host::require_leaf_covers(context.template option<https>().credentials,
                                    context.template option<mdns>().name);
    auto listener = Context::listen(*context.env.stack, context.template option<https>().port);
    if (listener)
      listener_.emplace(std::move(*listener));
    context.env.https = &server_.stats();
    context.env.https_budget = &server_.budget();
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

  // Both accept loops (`plain` on the environment's port), owning the plain listener: both
  // close when the server stops.
  template <class Router>
  vtr::task<void> serve(listener_type plain, buffer_pool& conn_pool, buffer_pool& resp_pool,
                        Router& router, const http::server_config& cfg, http::server_stats& stats) {
    co_await server_.serve(plain, *listener_, *env_->ex, *env_->ex, conn_pool, resp_pool, router,
                           cfg, stats, env_->stop, vtr::default_frames);
    listener_.reset(); // closed while the stack is there: the environment goes after it
  }

private:
  environment* env_;
  random::seeded_source entropy_; // the DRBG's, reseeds included
  web_host::uptime_clock<exec::executor> clock_;
  server_type server_;
  std::optional<listener_type> listener_; // https::port, from the constructor
};

} // namespace sim_host

} // namespace vtr::web

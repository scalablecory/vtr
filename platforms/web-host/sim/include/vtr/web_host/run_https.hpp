// The simulated host's `web::run<Api>(web::https{...}, state...)` (decision 0103), which
// <vtr/web/https.hpp> includes: the table on the environment's port and on `https::port`,
// one router and one budget (web_host::https_server), its DRBG from a source seeded by the
// environment's seed and its clock the executor's time. As the plain run, it starts serving
// and returns; the environment owns what it built.
#pragma once

#include <utility>
#include <vtr/web/app.hpp>
#include <vtr/web_host/https.hpp>

namespace vtr::web {

namespace sim_host {

// What the HTTPS run builds: the plain bundle and the TLS server.
template <class Api, class... State>
struct https_bundle : bundle<Api, State...> {
  // `secure` (its credentials) must outlive the bundle.
  template <class... Args>
  https_bundle(environment& env, const https& secure, Args&&... args)
      : bundle<Api, State...>(env, std::forward<Args>(args)...),
        entropy(env.seed.k0 ^ env.seed.k1 ^ 0x68747470735f6472ull), clock{env.ex},
        server(secure.credentials, random::entropy_ref(entropy), tls::clock_ref(clock)) {}

  random::seeded_source entropy; // the DRBG's, reseeds included
  web_host::uptime_clock<exec::executor> clock;
  web_host::https_server<net::legacy::tcp_listener> server;
};

// Both accept loops, owning their listeners: they close when the server stops.
template <class Router>
vtr::task<void> serve_https(net::legacy::tcp_listener plain, net::legacy::tcp_listener secure,
                            exec::executor& ex, buffer_pool& conn_pool, buffer_pool& resp_pool,
                            web_host::https_server<net::legacy::tcp_listener>& server,
                            Router& router, const http::server_config& cfg,
                            http::server_stats& stats, io::cancel_token stop) {
  co_await server.serve(plain, secure, ex, ex, conn_pool, resp_pool, router, cfg, stats, stop,
                        vtr::default_frames);
}

} // namespace sim_host

// Builds the application from `state` on sim_host::current and starts serving it on the
// environment's port and on `secure.port` (see the header comment): 0, or 1 when a port
// cannot be listened on. `secure.credentials` must outlive the environment.
template <class Api, class... State>
int run(const https& secure, State&&... state) {
  sim_host::environment* env = sim_host::current;
  VTR_ASSERT(env != nullptr && env->stack != nullptr && env->ex != nullptr);
  using bundle_type = sim_host::https_bundle<Api, std::decay_t<State>...>;
  auto* built = new bundle_type(*env, secure, std::forward<State>(state)...);
  env->own(built, [](void* p) { delete static_cast<bundle_type*>(p); });
  env->server = &built->stats;
  env->router = &built->app.stats();
  env->https = &built->server.stats();
  env->https_budget = &built->server.budget();
  if constexpr (bundle_type::application_type::fetches)
    env->fetches = &built->parts.fetch.stats();
  auto listener = net::legacy::tcp_listen(*env->stack, env->port);
  auto secure_listener = net::legacy::tcp_listen(*env->stack, secure.port);
  if (!listener || !secure_listener)
    return 1;
  env->ex->spawn(sim_host::serve_https(std::move(*listener), std::move(*secure_listener), *env->ex,
                                       built->conn_pool, built->resp_pool, built->server,
                                       built->app.handler(), built->cfg, built->stats, env->stop));
  return 0;
}

} // namespace vtr::web

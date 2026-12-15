// The Linux host's server for web::https (decision 0103), which <vtr/web/https.hpp>
// includes: `web::run<Api>(web::https{...}, state...)` serves the table on the host's port
// and on HTTPS (the application's port, or `--https-port N`), one router and one budget
// (web_host::https_server), until a signal. The server's DRBG comes from getrandom(2), its
// clock is the wall clock; both, and the server with its TLS memory, are static.
#pragma once

#include <cstdio>
#include <tuple>
#include <utility>
#include <vtr/random/getrandom.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/linux_tls.hpp>

namespace vtr::web {

namespace linux_host {

// HTTP and HTTPS: the second listener, then both accept loops with the signal watcher.
class secure_server {
public:
  // The https option (its credentials) must outlive the server; the others are the run's.
  template <class... Options>
  explicit secure_server(std::tuple<const Options&...> options) noexcept
      : secure_(&std::get<const https&>(options)) {}

  // Listens on the HTTPS port and builds the TLS server (a panic when getrandom fails or
  // the key is not the leaf's); false when the port cannot be listened on.
  bool open(uring::ring& ring) {
    const std::uint16_t port = settings.https_port != 0 ? settings.https_port : secure_->port;
    auto listener = uring::legacy::listen(ring, {io::ipv4_address::any(), port});
    if (!listener) {
      std::fprintf(stderr, "cannot listen on port %u\n", unsigned{port});
      return false;
    }
    listener_.emplace(std::move(*listener));
    static random::getrandom_source entropy; // the DRBG reseeds from it
    static unix_clock wall;
    static web_host::https_server<uring::legacy::tcp_listener> tls(
        secure_->credentials, random::entropy_ref(entropy), tls::clock_ref(wall));
    server_ = &tls;
    return true;
  }
  void announce() const {
    std::printf("serving on https://127.0.0.1:%u/\n", unsigned{listener_->local_endpoint().port()});
  }
  template <class Router>
  vtr::task<void> serve(uring::ring& ring, exec::executor& ex,
                        uring::legacy::tcp_listener& listener, Router& router,
                        io::cancel_source& stop) {
    const http::server_config cfg = web_host::server_config();
    http::server_stats stats;
    ex.spawn(watch_signals(ring, stop));
    co_await server_->serve(listener, *listener_, ex, ex, conn_pool, resp_pool, router, cfg, stats,
                            stop.token(), vtr::default_frames);
  }

private:
  const https* secure_;
  std::optional<uring::legacy::tcp_listener> listener_; // the HTTPS port's, from open
  web_host::https_server<uring::legacy::tcp_listener>* server_ = nullptr;
};

// web::https: the secure server.
template <>
struct server_for<true> {
  using type = secure_server;
};

} // namespace linux_host

} // namespace vtr::web

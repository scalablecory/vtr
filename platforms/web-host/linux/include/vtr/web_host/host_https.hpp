// The Linux host's server for web::https (decision 0103), which <vtr/web/https.hpp> includes:
// `web::run<Api>(web::https{...}, state...)` serves the table on the host's port and on HTTPS (the
// application's port, or `--https-port N`), one router and one budget (web_host::https_server),
// until a signal. The server's DRBG comes from getrandom(2), its clock is the wall clock; both, and
// the server with its TLS memory, are static. Without credentials (`web::https{}`) the host makes a
// key and a self-signed certificate naming 127.0.0.1, and ::1 with web::ipv6 (commonName "vtr";
// with web::mdns its label as commonName and `<label>.local` as dNSName) at start and prints its
// fingerprint and key pin on stdout, and again after reissuing it for the label a conflict made the
// responder take (named); given credentials must cover `<label>.local` with web::mdns, or the host
// panics at start. With web::h2 the server offers HTTP/2 by ALPN, and without web::h3 announces it
// on the plain port by Alt-Svc (web_host::serve_announcing_h2). With web::ipv6 the HTTPS listener
// is dual-stack, as the HTTP one.
#pragma once

#include <cstdio>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/random/getrandom.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/alt_svc.hpp>
#include <vtr/web_host/https.hpp>
#include <vtr/web_host/linux_tls.hpp>
#include <vtr/web_host/self_signed.hpp>

namespace vtr::web {

namespace linux_host {

// The process's self-signed identity, made at the first call, naming `label` (web::mdns's,
// or nullptr without it) as self_signed's constructor says.
inline web_host::self_signed& self_signed_identity(const char* label) noexcept {
  static random::getrandom_source entropy; // the DRBG reseeds from it
  static web_host::self_signed identity(random::entropy_ref(entropy), label);
  return identity;
}

// The secure server's HTTP/3 side without web::h3: nothing.
struct no_h3_side {};
// The secure server's HTTP/3 side: no_h3_side, unless the set has web::h3 (`H3`), whose
// header (<vtr/web_host/host_h3.hpp>) specializes this.
template <bool V6, bool H3>
struct h3_side_of {
  using type = no_h3_side;
};

// HTTP and HTTPS: the second listener (dual-stack with web::ipv6: `V6`), then both accept
// loops with the signal watcher; the handshakes reported to `Reports`. `Versions` are the
// HTTP versions over TLS (web_host::tls_versions). `Https` is the option's type: given
// credentials (https<tls_credentials>) nothing of the self-signed identity is compiled.
// With web::h3 (`H3`) HTTP/3 on UDP at the HTTPS port too.
template <class Https, class Reports, class Versions, bool V6, bool H3 = false>
class secure_server {
public:
  static constexpr bool self_signed = Https::self_signed;
  using server_type = web_host::https_server<served_listener_type<V6>, alloc::default_pool, Reports,
                                             Versions, web_host::tls_provider_for<H3>>;
  using h3_type = typename h3_side_of<V6, H3>::type;

  // The https option (its credentials) and the mdns one, if any, must outlive the server;
  // the others are the run's.
  template <class... Options>
  explicit secure_server(std::tuple<const Options&...> options) noexcept
    requires(!H3)
      : secure_(&std::get<const Https&>(options)), label_(mdns_label(options)),
        connections_(served_connections(options)) {}
  // With web::h3: its side built from the options too (constructed apart, so a program
  // without it builds nothing of it, at -Og included).
  template <class... Options>
  explicit secure_server(std::tuple<const Options&...> options) noexcept
    requires(H3)
      : secure_(&std::get<const Https&>(options)), label_(mdns_label(options)),
        connections_(served_connections(options)), h3_(options) {}

  // Listens on the HTTPS port and builds the TLS server (a panic when getrandom fails, the
  // key is not the leaf's, or with web::mdns given credentials whose leaf does not cover
  // `<label>.local`); false when the port cannot be listened on.
  bool open(uring::ring& ring) {
    if constexpr (!self_signed)
      if (label_ != nullptr)
        web_host::require_leaf_covers(secure_->credentials, label_);
    const std::uint16_t port = settings.https_port != 0 ? settings.https_port : secure_->port;
    auto listener = listen_on<V6>(ring, port, connections_);
    if (!listener) {
      std::fprintf(stderr, "cannot listen on port %u\n", unsigned{port});
      return false;
    }
    listener_.emplace(std::move(*listener));
    if constexpr (self_signed) {
      identity_ = &self_signed_identity(label_);
      reissue();
    }
    static random::getrandom_source entropy; // the DRBG reseeds from it
    static unix_clock wall;
    static server_type tls(credentials(), random::entropy_ref(entropy), tls::clock_ref(wall));
    tls.limit_connections(connections_);
    server_ = &tls;
    if constexpr (H3)
      return h3_.open(ring, port, credentials());
    return true;
  }
  // Closes the HTTPS listener (and with web::h3 the UDP socket) open took from the ring;
  // run_with calls it before the ring ends, whether or not open ran or succeeded.
  void close() noexcept {
    listener_.reset();
    if constexpr (H3)
      h3_.close();
  }
  // Where the handshakes are reported (run_with, after open, with web::event_log).
  void report_to(const Reports& reports) noexcept {
    if constexpr (web_host::reports_anything<Reports>)
      server_->report_to(reports);
  }
  void announce() const {
    print_serving<V6>("https", listener_->local_endpoint().port());
    if constexpr (H3)
      h3_.announce();
    if constexpr (self_signed)
      print_identity();
  }
  // With web::mdns and no credentials, the mDNS part's name watch (run_with points it
  // here): `label` is the name answered for, and when a conflict changed it (RFC 6762 9) the
  // certificate is reissued naming it, and its fingerprint printed again.
  static void named(void* server, const char* label) noexcept
    requires self_signed
  {
    auto* self = static_cast<secure_server*>(server);
    if (!self->identity_->rename(label))
      return;
    self->reissue();
    self->print_identity();
    std::fflush(stdout);
  }
  // Points the application's web::tls_identity, if it has one, at the identity.
  template <class App>
  void connect(App& app) const noexcept {
    if constexpr (self_signed)
      web_host::connect_identity(app, identity_);
    else
      web_host::connect_identity(app, nullptr);
  }
  // The HTTPS port listened on (after open), which web::mdns advertises.
  [[nodiscard]] std::uint16_t https_port() const noexcept {
    return listener_->local_endpoint().port();
  }
  template <class Router>
  vtr::task<void> serve(uring::ring& ring, exec::executor& ex, served_listener_type<V6>& listener,
                        Router& router, alloc::arena_memory& memory, io::cancel_source& stop,
                        io::cancel_token cut) {
    http::server_config cfg = web_host::server_config();
    cfg.cut = cut;
    ex.spawn(watch_signals(ring, stop));
    if constexpr (H3)
      co_await h3_.side().serve(*server_, listener, *listener_, ex, ex, conn_pool, resp_pool,
                                router, cfg, stats_, stop.token(), vtr::default_frames, memory);
    else if constexpr (!std::is_same_v<Versions, web_host::h1_only>)
      co_await web_host::serve_announcing_h2(*server_, listener, *listener_, ex, ex, conn_pool,
                                             resp_pool, router, cfg, stats_, stop.token(),
                                             vtr::default_frames, memory);
    else
      co_await server_->serve(listener, *listener_, ex, ex, conn_pool, resp_pool, router, cfg,
                              stats_, stop.token(), vtr::default_frames, memory);
    // With HTTP/2, the connections it served, the most connection buffers one of them
    // held at once, and the most the shared pool had leased at once (it grows as used: no
    // total to give).
    if constexpr (!std::is_same_v<Versions, web_host::h1_only>) {
      std::printf("h2 connections: %llu\n",
                  static_cast<unsigned long long>(server_->versions().stats.connections));
      std::printf("h2 buffers: at most %llu per connection, %llu leased from the pool\n",
                  static_cast<unsigned long long>(server_->versions().stats.buffers_peak),
                  static_cast<unsigned long long>(conn_pool.stats().high_water_live /
                                                  conn_pool.buffer_size()));
      std::fflush(stdout);
    }
  }
  // The server's and the handshakes' counters (web::metrics reads them; the second only
  // after open).
  [[nodiscard]] const http::server_stats& server_stats() const noexcept { return stats_; }
  [[nodiscard]] const web_host::https_stats& tls_stats() const noexcept { return server_->stats(); }
  // With web::h2, HTTP/2's counters (web::metrics reads them; only after open).
  [[nodiscard]] const auto& h2_stats() const noexcept
    requires(!std::is_same_v<Versions, web_host::h1_only>)
  {
    return server_->versions().stats;
  }
  // With web::h3, its service (web::metrics reads its counters; null until open built it).
  [[nodiscard]] const auto* h3_service() const noexcept
    requires H3
  {
    return h3_.service();
  }

private:
  // web::mdns's label among `options`, or nullptr when the set has none.
  template <class... Options>
  static const char* mdns_label(std::tuple<const Options&...> options) noexcept {
    if constexpr ((std::is_same_v<Options, mdns> || ...))
      return std::get<const mdns&>(options).name;
    else {
      (void)options;
      return nullptr;
    }
  }

  // Issues the self-signed certificate naming 127.0.0.1, and ::1 with web::ipv6.
  void reissue() noexcept
    requires self_signed
  {
    const io::ipv4_address loopback = io::ipv4_address::from_octets(127, 0, 0, 1);
    if constexpr (V6) {
      const io::ipv6_address loopback6 = io::ipv6_address::loopback();
      identity_->issue(std::span(&loopback, 1), std::span(&loopback6, 1));
    } else {
      identity_->issue(std::span(&loopback, 1));
    }
  }
  // The certificate's fingerprint and the key's pin on stdout (hello_linux_test.py reads
  // them).
  void print_identity() const noexcept
    requires self_signed
  {
    const auto fingerprint = identity_->fingerprint();
    const auto pin = identity_->pin();
    std::printf("certificate: self-signed, sha256 fingerprint %.*s\n",
                static_cast<int>(fingerprint.size()), fingerprint.data());
    std::printf("certificate: key pin %.*s\n", static_cast<int>(pin.size()), pin.data());
  }

  // The option's credentials, or the self-signed identity's (after open made it).
  tls_credentials credentials() const noexcept {
    if constexpr (self_signed)
      return identity_->credentials();
    else
      return secure_->credentials;
  }

  struct no_identity {};
  const Https* secure_;
  const char* label_;    // web::mdns's label, which the certificate covers; nullptr: none
  unsigned connections_; // served at once over both ports (served_connections)
  std::optional<served_listener_type<V6>> listener_; // the HTTPS port's, from open
  // Without credentials, the self-signed identity, from open; nothing otherwise.
  [[no_unique_address]] std::conditional_t<self_signed, web_host::self_signed*, no_identity>
      identity_{};
  server_type* server_ = nullptr;
  http::server_stats stats_{}; // both ports' requests, while serve runs
  // With web::h3: the HTTP/3 side (its socket and service, from open).
  [[no_unique_address]] h3_type h3_;
};

// web::https: the secure server, with HTTP/2 when the set has web::h2, HTTP/3 with web::h3.
template <class Https, bool H2, class Reports, bool V6, bool H3>
  requires web_host::https_option<Https>
struct server_for<Https, H2, Reports, V6, H3> {
  using type = secure_server<Https, Reports, typename web_host::tls_versions<H2>::type, V6, H3>;
};

} // namespace linux_host

} // namespace vtr::web

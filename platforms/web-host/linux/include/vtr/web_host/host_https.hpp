// The Linux host's server for web::https (decision 0103), which <vtr/web/https.hpp> includes:
// `web::run<Api>(web::https{...}, state...)` serves the table on the host's port and on HTTPS (the
// application's port, or `--https-port N`), one router and one budget (web_host::https_server),
// until a signal. The server's DRBG comes from getrandom(2), its clock is the wall clock; both, and
// the server with its TLS memory, are static. Without credentials (`web::https{}`) the host makes a
// key and a self-signed certificate naming 127.0.0.1, and ::1 with web::ipv6 (commonName "vtr";
// with web::mdns its label as commonName and `<label>.local` as dNSName) at start and prints its
// fingerprint and key pin on stdout, and again after reissuing it for the label a conflict made the
// responder take (named); given credentials must cover `<label>.local` with web::mdns, or the host
// panics at start. With web::h2 the server offers HTTP/2 by ALPN. With web::ipv6 the HTTPS listener
// is dual-stack, as the HTTP one.
#pragma once

#include <cstdio>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/random/getrandom.hpp>
#include <vtr/web/app.hpp>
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

// The web::https option's type `Https` with web::buffer_waits's `Waits` in the same set, as
// secure_server's first argument.
template <class Https, class Waits>
struct waiting_https;
// The option types secure_server's first argument names: web::https's alone,
template <class Https>
struct https_parts {
  using option_type = Https;
  using waits_type = void;
};
// or web::buffer_waits's too.
template <class Https, class Waits>
struct https_parts<waiting_https<Https, Waits>> {
  using option_type = Https;
  using waits_type = Waits;
};
// With web::buffer_waits: the option, which outlives the server, and the buffers, made when
// it starts to serve.
template <class Waits>
struct waiting_state {
  const Waits* option = nullptr;
  std::optional<typename Waits::buffers_type> buffers;
};
template <>
struct waiting_state<void> {};

// HTTP and HTTPS: the second listener (dual-stack with web::ipv6: `V6`), then both accept
// loops with the signal watcher; the handshakes reported to `Reports`. `Versions` are the
// HTTP versions over TLS (web_host::tls_versions). `Https` is the option's type: given
// credentials (https<tls_credentials>) nothing of the self-signed identity is compiled; or
// waiting_https, with web::buffer_waits beside it.
template <class Https, class Reports, class Versions, bool V6>
class secure_server {
  using option_type = typename https_parts<Https>::option_type;
  using waits_type = typename https_parts<Https>::waits_type; // void without the option
  static constexpr bool waits = !std::is_void_v<waits_type>;

public:
  static constexpr bool self_signed = option_type::self_signed;
  using server_type =
      web_host::https_server<web_host::carried_listener<waits_type, listener_type<V6>>,
                             alloc::default_pool, Reports, Versions>;

  // The https option (its credentials), the mdns and the buffer_waits one, if any, must
  // outlive the server; the others are the run's.
  template <class... Options>
  explicit secure_server(std::tuple<const Options&...> options) noexcept
      : secure_(&std::get<const option_type&>(options)), label_(mdns_label(options)),
        connections_(web_host::connection_limit_of(options)) {
    if constexpr (waits)
      waiting_.option = &std::get<const waits_type&>(options);
  }

  // Listens on the HTTPS port and builds the TLS server (a panic when getrandom fails, the
  // key is not the leaf's, or with web::mdns given credentials whose leaf does not cover
  // `<label>.local`); false when the port cannot be listened on.
  bool open(uring::ring& ring) {
    if constexpr (!self_signed)
      if (label_ != nullptr)
        web_host::require_leaf_covers(secure_->credentials, label_);
    const std::uint16_t port = settings.https_port != 0 ? settings.https_port : secure_->port;
    auto listener = listen_on<V6>(ring, port);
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
    return true;
  }
  // Where the handshakes are reported (run_with, after open, with web::event_log).
  void report_to(const Reports& reports) noexcept {
    if constexpr (web_host::reports_anything<Reports>)
      server_->report_to(reports);
  }
  void announce() const {
    print_serving<V6>("https", listener_->local_endpoint().port());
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
  vtr::task<void> serve(uring::ring& ring, exec::executor& ex, listener_type<V6>& listener,
                        Router& router, alloc::arena_memory& memory, io::cancel_source& stop) {
    ex.spawn(watch_signals(ring, stop));
    if constexpr (waits) {
      auto& buffers = waiting_.buffers.emplace(ex, conn_pool.buffer_size(), resp_pool.buffer_size(),
                                               waiting_.option->connection_pages,
                                               waiting_.option->response_pages);
      co_await buffers.serve(*server_, std::move(listener), std::move(*listener_), router, cfg_,
                             stats_, stop.token(), vtr::default_frames, memory);
    } else {
      co_await server_->serve(listener, *listener_, ex, ex, conn_pool, resp_pool, router, cfg_,
                              stats_, stop.token(), vtr::default_frames, memory);
    }
    // With HTTP/2, the connections it served, the most connection buffers one of them
    // held at once, and the most the shared pool had leased at once (it grows as used: no
    // total to give).
    if constexpr (!std::is_same_v<Versions, web_host::h1_only>) {
      std::printf("h2 connections: %llu\n",
                  static_cast<unsigned long long>(server_->versions().stats.connections));
      const buffer_pool& pool = shared_pool();
      std::printf(
          "h2 buffers: at most %llu per connection, %llu leased from the pool\n",
          static_cast<unsigned long long>(server_->versions().stats.buffers_peak),
          static_cast<unsigned long long>(pool.stats().high_water_live / pool.buffer_size()));
      std::fflush(stdout);
    }
  }
  // The server's and the handshakes' counters (web::metrics reads them; the second only
  // after open).
  [[nodiscard]] const http::server_stats& server_stats() const noexcept { return stats_; }
  [[nodiscard]] const web_host::https_stats& tls_stats() const noexcept { return server_->stats(); }

private:
  // The connection buffers served from (after serve began).
  const buffer_pool& shared_pool() noexcept {
    if constexpr (waits)
      return waiting_.buffers->conn_pool();
    else
      return conn_pool;
  }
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
  const option_type* secure_;
  const char* label_;    // web::mdns's label, which the certificate covers; nullptr: none
  unsigned connections_; // served at once over both ports (web::connection_limit)
  std::optional<listener_type<V6>> listener_; // the HTTPS port's, from open
  // Without credentials, the self-signed identity, from open; nothing otherwise.
  [[no_unique_address]] std::conditional_t<self_signed, web_host::self_signed*, no_identity>
      identity_{};
  server_type* server_ = nullptr;
  // Read by connections that outlive serve (run_with drains them after it).
  const web_host::server_config_for<waits_type> cfg_ =
      web_host::settings_for<waits_type>(web_host::server_config());
  http::server_stats stats_{}; // both ports' requests, while serve runs
  [[no_unique_address]] waiting_state<waits_type> waiting_{};
};

// web::https: the secure server, with HTTP/2 when the set has web::h2, waiting for its
// buffers with web::buffer_waits (`Waits`).
template <class Https, bool H2, class Reports, bool V6, class Waits>
  requires web_host::https_option<Https>
struct server_for<Https, H2, Reports, V6, Waits> {
  using option_type = std::conditional_t<std::is_void_v<Waits>, Https, waiting_https<Https, Waits>>;
  using type = secure_server<option_type, Reports, typename web_host::tls_versions<H2>::type, V6>;
};

} // namespace linux_host

} // namespace vtr::web

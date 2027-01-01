// HTTPS on every web host (decision 0103): what an application asks for (`web::https`, its
// `web::tls_credentials`), and the server each host runs for it (`https_server`), which a
// composition that serves more than a route table (examples/web-app) uses as well. The
// server serves one handler on two listeners at once, plain HTTP and HTTP/1.1 over TLS 1.3
// (http over tls::stream over the listener's stream), under one connection budget.
// Applications include <vtr/web/https.hpp>, which adds the host's `run` for it; nothing of
// this is instantiated in one that does not.
//
// The budget (connection_budget): the host's connection limit (web::connection_limit,
// default_connection_limit without one) is served at once over both listeners, and each is
// guaranteed `listener_reserve` of them, or a quarter of the limit when that is fewer: a
// listener takes a connection only if the other could still reach its reserve afterwards.
// So a flood on one port (handshakes that never finish, slow requests) holds at most the
// limit less the reserve (max_https_connections at the default), and the other port is
// never starved. A plain connection over the budget gets a 503 and is
// closed (gracefully, as http::serve's); a TLS one is closed (nothing can be said before a
// handshake).
//
// Per TLS connection: a slot of TLS memory (tls_slot: received records, records to send,
// plaintext held while the transport is busy, the handshake's reassembly storage, the
// tls::server and the stream state), taken from the heap of the server's arena memory
// (`arena_memory::take`; a slot is larger than the heap's buckets, so a run of the page
// source) when the connection is admitted and given back when it ends, so an idle server
// holds none (decision 0113); the budget bounds how many are held. A refused slot is
// exhaustion: the connection is closed, counted in https_stats::slot_refusals. The
// handshake runs under a deadline, then http's connection over the TLS stream; the slot is
// given back once the stream's last send has completed (quiesce()). Without
// web::h2 no ALPN is offered and every connection is HTTP/1.1; with it (`Versions`,
// <vtr/web_host/https_h2.hpp>) the server offers "h2" then "http/1.1" (RFC 7301), serves a
// connection that chose "h2" with http2's server and any other (no ALPN from the client
// included) with http's; a client offering neither gets no_application_protocol (RFC 7301
// 3.2, the TLS server's).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <type_traits>
#include <vtr/arena/arena.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/accept_loop.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/telemetry/counters.hpp>
#include <vtr/tls/server.hpp>
#include <vtr/tls_stream/input_owner.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/web_host/crypto_features.hpp>
#include <vtr/web_host/delivery.hpp>
#include <vtr/web_host/limits.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/reports.hpp>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/hostname.hpp>

namespace vtr::web {

// The server's certificate chain (DER, leaf first, then its intermediates) and the leaf's
// P-256 private key, a 32-byte big-endian scalar. No default constructor: credentials are
// given whole. Both views must outlive the server (an image's constants, or what a host
// loaded).
struct tls_credentials {
  tls_credentials(tls::certificate_chain certificates,
                  std::span<const std::byte, 32> private_key) noexcept
      : chain(certificates), key(private_key) {}
  // A list of certificates that is gone when the line ends, before the server has read it.
  template <class Chain>
    requires(!std::is_lvalue_reference_v<Chain> && !std::ranges::borrowed_range<Chain> &&
             std::is_convertible_v<Chain, tls::certificate_chain>)
  tls_credentials(Chain&& certificates, std::span<const std::byte, 32> private_key) = delete;
  tls::certificate_chain chain;
  std::span<const std::byte, 32> key;
};

// The credentials of `web::https{}`: none given, so the host makes its own at start (https).
struct self_signed_credentials {};

// Both forms' `needs`: the listener, and connection slots for those that wait to be accepted
// and those that a flood opens past the budget while they are refused and closing.
inline constexpr web_host::option_needs https_needs{.connections = 16, .listeners = 1};

// An application's request for HTTPS, a host option (options.hpp):
// `web::run<Api>(web::https{...}, state...)` serves the table on the host's HTTP port and on
// `port` (decision 0103). Without credentials (`web::https{}`, so
// https<self_signed_credentials>) the host makes a key from its entropy and a self-signed
// certificate naming itself at start (decision 0108 items 18 and 19;
// <vtr/web_host/self_signed.hpp>), and prints its fingerprint and key pin. Given credentials
// (`web::https{.credentials = tls_credentials(...)}`, so https<tls_credentials>) it serves
// them, and links none of the self-signed code: the choice is the type's.
template <class Credentials = self_signed_credentials>
struct https {
  // A host finds the option by this flag (web_host::https_option).
  static constexpr bool serves_https = true;
  // Whether the host makes its own certificate (no credentials given).
  static constexpr bool self_signed = false;
  Credentials credentials;  // given whole; must outlive the host
  std::uint16_t port = 443; // the Linux host's --https-port replaces it
  static constexpr web_host::option_needs needs = https_needs;
};
// `web::https{}`: the same members, the credentials empty and defaulted, so
// `web::https{.port = N}` names every member it must.
template <>
struct https<self_signed_credentials> {
  static constexpr bool serves_https = true;
  static constexpr bool self_signed = true;
  [[no_unique_address]] self_signed_credentials credentials{};
  std::uint16_t port = 443;
  static constexpr web_host::option_needs needs = https_needs;
};

struct h2; // <vtr/web/h2.hpp>: HTTP/2 over TLS beside HTTP/1.1

} // namespace vtr::web

namespace vtr::web_host {
class self_signed; // <vtr/web_host/self_signed.hpp>
} // namespace vtr::web_host

namespace vtr::web {

// A state object an application passes to `run` beside `web::https{}` so its handlers can
// show the host's self-signed identity (a `/cert` route): the certificate's SHA-256
// fingerprint and the key's pin. The host connects it at start (web_host::connect_identity);
// both are empty with given credentials, and the fingerprint follows each reissue (a new
// address, or a new mDNS name after a conflict).
struct tls_identity {
  [[nodiscard]] std::string_view fingerprint() const noexcept;
  [[nodiscard]] std::string_view pin() const noexcept;
  const web_host::self_signed* source = nullptr; // set by the host, which outlives it
};

// A handler: `identity` as text in the request's arena, "sha256 FINGERPRINT\npin PIN\n"
// (curl's --pinnedpubkey takes PIN). Route it as `web::get<"/cert", web::tls_identity_page>`.
// Throws: `vtr::out_of_space` (`errc::no_space`) when the arena has no room for the text.
[[nodiscard]] std::string_view tls_identity_page(const tls_identity& identity,
                                                 alloc::arena& scratch);

} // namespace vtr::web

namespace vtr::web_host {

// Points the application's web::tls_identity state, if it passed one, at `identity` (null
// with given credentials). `App` is web_host::application or a host's application over one
// (with its `state<T>()`); another (examples/web-app's) has none to point.
template <class App>
void connect_identity(App& app, const self_signed* identity) noexcept {
  if constexpr (requires { app.template state<web::tls_identity>(); }) {
    if (web::tls_identity* state = app.template state<web::tls_identity>())
      state->source = identity;
  } else {
    (void)app;
    (void)identity;
  }
}

// The HTTP versions an https_server serves over TLS: HTTP/1.1 alone (no ALPN offered), or
// with web::h2 the specialization <vtr/web_host/https_h2.hpp> gives (ALPN "h2" and
// "http/1.1"). Its `serve` is called for a connection whose ALPN is "h2".
struct h1_only {};
// Picks the versions type for an option set: h1_only unless web::h2 was asked for.
template <bool H2>
struct tls_versions {
  using type = h1_only;
};

using tls_provider = tls::default_provider;
using tls_signer = crypto::ecdsa_p256_sha256::signer;
// With web::h3: the provider of both the TLS server over TCP and QUIC's TLS session
// (<vtr/web_host/https_h3.hpp>), so the two share one tls::server type and the image links
// its handshake once (decision 0217). Without it, tls_provider: no QUIC state at all.
using tls_quic_provider = tls::with_quic_option<tls_provider>;
template <bool H3>
using tls_provider_for = std::conditional_t<H3, tls_quic_provider, tls_provider>;

// The most TLS connections the default budget admits at once (so TLS slots held at once).
inline constexpr unsigned max_https_connections = default_connection_limit - listener_reserve;

// The connection budget shared by the plain (0) and TLS (1) listeners (the header comment).
struct connection_budget {
  static constexpr unsigned plain = 0, secure = 1;
  unsigned total = default_connection_limit;
  unsigned reserve = listener_reserve;
  std::array<unsigned, 2> active{}, peak{};
  std::array<std::uint64_t, 2> refused{};

  // Takes a connection for `listener` (plain or secure) if, afterwards, the other listener
  // can still reach its reserve: active[listener] + 1 + max(active[other], reserve) <= total.
  bool admit(unsigned listener) noexcept {
    const unsigned other = active[1 - listener];
    if (active[listener] + 1 + std::max(other, reserve) > total) {
      ++refused[listener];
      return false;
    }
    peak[listener] = std::max(peak[listener], ++active[listener]);
    return true;
  }
  void release(unsigned listener) noexcept { --active[listener]; }
};

// True when `key` is the private half of the key in the leaf's (chain[0]) certificate. A
// mismatch would start cleanly and fail every handshake at the client, so https_server
// refuses it at construction and the Linux file loader (linux_tls.hpp) at startup.
inline bool key_matches_leaf(tls::certificate_chain chain, const tls_signer& key) noexcept {
  if (chain.empty())
    return false;
  const auto cert = x509::parse(chain[0]);
  if (!cert || cert->key.algorithm != x509::key_algorithm::ec_p256)
    return false;
  return std::ranges::equal(cert->key.key, std::span<const std::byte>(key.public_key()));
}

// True when the leaf's (chain[0]) subjectAltName has a dNSName matching `name` (RFC 9525
// 6.3, x509::match_dns; never the subject's common name). A host serving web::mdns beside
// web::https checks `<label>.local`, so the name it answers for is the one clients verify.
inline bool leaf_covers(tls::certificate_chain chain, std::string_view name) noexcept {
  if (chain.empty())
    return false;
  const auto cert = x509::parse(chain[0]);
  if (!cert || !cert->has_san)
    return false;
  bool found = false;
  x509::for_each_name(cert->san, [&](const x509::general_name& entry) {
    if (entry.type == x509::name_type::dns_name &&
        x509::match_dns({reinterpret_cast<const char*>(entry.value.data()), entry.value.size()},
                        name))
      found = true;
    return !found;
  });
  return found;
}

// Panics unless the leaf covers `<label>.local`: a host serving web::mdns (whose `label`
// this is) beside web::https calls it at start, so clients that find the host by its mDNS
// name can verify it.
inline void require_leaf_covers(const web::tls_credentials& credentials,
                                const char* label) noexcept {
  constexpr std::string_view suffix = ".local";
  std::array<char, 64 + suffix.size()> name{}; // a label is at most 63 bytes
  const std::string_view head(label);
  bool covered = false;
  if (head.size() + suffix.size() <= name.size()) {
    std::memcpy(name.data(), head.data(), head.size());
    std::memcpy(name.data() + head.size(), suffix.data(), suffix.size());
    covered = leaf_covers(credentials.chain, {name.data(), head.size() + suffix.size()});
  }
  if (!covered)
    vtr::panic("web host: the certificate does not cover the mDNS name (<label>.local)");
}

// The largest server flight is its first (the chain plus about 400 bytes; tls README), and
// `out` holds it whole; a record of application data is at most `plain` plus its overhead.
inline constexpr std::size_t tls_out_size = 8192;
inline constexpr std::size_t tls_plain_size = 4096;
// A ClientHello split across records is reassembled here (curl's is under 1 KiB; one with
// a post-quantum key share about 2 KiB).
inline constexpr std::size_t tls_storage_size = 8192;
inline constexpr std::size_t max_chain_bytes = tls_out_size - 1024;

// The listeners give streams in the form from before decision 0096 (io::legacy_stream,
// every failure a value) because http takes that form; tls::stream_state takes the
// converted stream under it, and http gets the TLS stream's handle in the old form.
// Mirrored in examples/https/https_app.hpp: change both.
//
// converted_of: the stream type under `T` (T itself unless it is an io::legacy_stream).
template <class T>
struct converted_of {
  using type = T;
};
// An io::legacy_stream's: the stream it wraps.
template <class S>
struct converted_of<io::legacy_stream<S>> {
  using type = S;
};

// One TLS connection's memory, taken by the accept loop and given back by the connection's
// task, or by the read that the system still has then (the base: who owns `in`); its frames from
// `Frames`. The buffers are not cleared before use (the TLS stream writes each before it reads
// it), and wiped after it (give_slot).
// `Provider`: tls_provider_for (tls_quic_provider with web::h3). `Hook`: the TLS stream's pump
// hook (tls_pump_marks when the event log follows the connection).
template <class Stream, class Frames, class Provider = tls_provider, class Hook = tls::no_pump_hook>
struct tls_slot : tls::input_owner {
  using conn_type = tls::server<Provider, tls_signer>;
  using state_type =
      tls::stream_state<conn_type, typename converted_of<Stream>::type, Frames, Hook>;
  std::array<std::byte, tls::max_record> in;
  std::array<std::byte, tls_out_size> out;
  std::array<std::byte, tls_plain_size> plain;
  std::array<std::byte, tls_storage_size> storage;
  std::optional<conn_type> conn;
  std::optional<state_type> state;
  alloc::arena_memory* home = nullptr; // whose heap it came from
};

// The time since `timers` started, in milliseconds, standing in for a wall clock where a
// host has none (UEFI, the twin): the server issues no tickets, so it reads its clock for
// nothing a client sees. `timers` must outlive the clock.
template <class Timers>
struct uptime_clock {
  Timers* timers;
  std::uint64_t unix_ms() const noexcept {
    return static_cast<std::uint64_t>(timers->now().ns / 1'000'000);
  }
};

// The server's handshake counters.
struct https_stats {
  std::uint64_t handshakes = 0, handshake_failures = 0;
  std::uint64_t slot_refusals = 0; // admitted TLS connections closed: the heap refused a slot
};

// The DRBG instantiated from `entropy`, or a panic (the host cannot serve HTTPS without it).
crypto::hmac_drbg drbg_or_panic(random::entropy_ref entropy) noexcept;
// The signer of `key`, checked against the chain's leaf, or a panic.
tls_signer signer_or_panic(const web::tls_credentials& credentials) noexcept;

// Serves a handler on a plain and a TLS listener (the header comment). `Frames` is the
// frame source its connections' coroutines take (the composition's, or the platform
// default); each handshake's end is reported to `Reports` (reports.hpp: a host's event log,
// or nothing); `Versions` is the HTTP versions over TLS (tls_versions); `Provider` the TLS
// provider (tls_provider_for: with web::h3, the one QUIC's session uses too). Built once and
// never moved (its connections point at it); the TLS slots come from the heap as
// connections are admitted (the header comment), so the object itself is small.
template <io::stream_listener Listener, class Frames = alloc::default_pool,
          class Reports = no_reports, class Versions = h1_only, class Provider = tls_provider>
class https_server {
public:
  using stream_type = typename Listener::stream_type;
  using slot_type =
      tls_slot<stream_type, Frames, Provider,
               std::conditional_t<reports_events<Reports>, tls_pump_marks, tls::no_pump_hook>>;
  // The memory a TLS connection holds while it is served.
  static constexpr std::size_t slot_bytes = sizeof(slot_type);

  // Instantiates the DRBG from `entropy` and builds the signer from `credentials`, which
  // must outlive the server, as must the source behind `entropy` (the DRBG reseeds from
  // it). Panics when the DRBG cannot be instantiated, the chain is empty or over
  // max_chain_bytes, or the key is not the leaf's (a P-256 leaf). `clock` is read for
  // tickets alone, which are off.
  https_server(const web::tls_credentials& credentials, random::entropy_ref entropy,
               tls::clock_ref clock, time::duration handshake_timeout = time::seconds(10)) noexcept;
  https_server(const https_server&) = delete;
  https_server& operator=(const https_server&) = delete;

  // Where the handshakes are reported from now on (the host, once its event log is built).
  void report_to(const Reports& reports) noexcept { reports_ = reports; }
  // Where they go: h3_side's HTTP/3 handshakes go there too.
  [[nodiscard]] const Reports& reports() const noexcept { return reports_; }

  // Serves `connections` (1 or more) at once over both listeners, each guaranteed
  // reserve_for(connections) of them: the host's connection limit. Before serve; without a
  // call, default_connection_limit.
  void limit_connections(unsigned connections) noexcept {
    budget_.total = connections;
    budget_.reserve = reserve_for(connections);
  }
  [[nodiscard]] const connection_budget& budget() const noexcept { return budget_; }
  [[nodiscard]] const https_stats& stats() const noexcept { return stats_; }
  // TLS slots held now, one per TLS connection being served.
  [[nodiscard]] unsigned slots_in_use() const noexcept { return slots_in_use_; }

  // Both accept loops until `stop`; every connection's coroutine frames from `frames`, its
  // requests' arenas over `memory` (which must outlive the loops, and the reads that the system
  // still has after them).
  template <io::stream_listener Plain, io::timer_service Timers, http::spawner Spawner,
            class Handler>
  vtr::task<void> serve(Plain& plain, Listener& secure, Timers& timers, Spawner& sp,
                        buffer_pool& cp, buffer_pool& rp, Handler& handler,
                        const http::server_config& cfg, http::server_stats& st,
                        io::cancel_token stop, Frames& frames, alloc::arena_memory& memory) {
    memory_ = &memory;
    if constexpr (!std::is_same_v<Versions, h1_only>)
      versions_.configure(cfg);
    // Each loop awaited where it is called, so its frame goes into this one's.
    using plain_t = plain_policy<typename Plain::stream_type, Timers, Spawner, Handler>;
    using tls_t = tls_policy<Timers, Spawner, Handler>;
    co_await when_all(
        io::accept_loop(plain, timers, plain_t{*this, timers, sp, cp, rp, handler, cfg, st, frames},
                        stop),
        io::accept_loop(secure, timers, tls_t{*this, timers, sp, cp, rp, handler, cfg, st, frames},
                        stop));
  }
  // As above, `plain`'s connections answered by `plain_handler` and the TLS ones by
  // `secure_handler` (the same table with each port's Alt-Svc, alt_svc.hpp).
  template <io::stream_listener Plain, io::timer_service Timers, http::spawner Spawner,
            class PlainHandler, class SecureHandler>
  vtr::task<void> serve(Plain& plain, Listener& secure, Timers& timers, Spawner& sp,
                        buffer_pool& cp, buffer_pool& rp, PlainHandler& plain_handler,
                        SecureHandler& secure_handler, const http::server_config& cfg,
                        http::server_stats& st, io::cancel_token stop, Frames& frames,
                        alloc::arena_memory& memory) {
    memory_ = &memory;
    if constexpr (!std::is_same_v<Versions, h1_only>)
      versions_.configure(cfg);
    using plain_t = plain_policy<typename Plain::stream_type, Timers, Spawner, PlainHandler>;
    using tls_t = tls_policy<Timers, Spawner, SecureHandler>;
    co_await when_all(
        io::accept_loop(plain, timers,
                        plain_t{*this, timers, sp, cp, rp, plain_handler, cfg, st, frames}, stop),
        io::accept_loop(secure, timers,
                        tls_t{*this, timers, sp, cp, rp, secure_handler, cfg, st, frames}, stop));
  }

  // The counters, as `https.*` (examples/web-app/report.hpp's emit).
  template <class Emit>
  void report(Emit&& emit) const {
    const telemetry::counter c[] = {
        {"handshakes", stats_.handshakes},
        {"handshake_failures", stats_.handshake_failures},
        telemetry::gauge("plain_active", budget_.active[0]),
        telemetry::gauge("tls_active", budget_.active[1]),
        telemetry::peak("plain_peak", budget_.peak[0]),
        telemetry::peak("tls_peak", budget_.peak[1]),
        {"plain_refused", budget_.refused[0]},
        {"tls_refused", budget_.refused[1]},
        {"slot_refusals", stats_.slot_refusals},
        telemetry::gauge("slots_in_use", slots_in_use()),
        // Whether AES-GCM runs on the CPU's instructions.
        telemetry::gauge("aes_instructions", tls_cfg_.cpu.aes && tls_cfg_.cpu.clmul)};
    emit("https", std::span<const telemetry::counter>(c));
    if constexpr (!std::is_same_v<Versions, h1_only>)
      versions_.report(emit);
  }
  // The versions served over TLS beside HTTP/1.1 (their counters).
  [[nodiscard]] const Versions& versions() const noexcept { return versions_; }

private:
  // A TLS slot from the heap of the arena memory serve() was given, or null when it refuses
  // (counted); give_slot returns one.
  slot_type* take_slot() noexcept {
    void* place = memory_->take(memory_->ctx, sizeof(slot_type), alignof(slot_type));
    if (place == nullptr) {
      ++stats_.slot_refusals;
      return nullptr;
    }
    ++slots_in_use_;
    auto* const made = ::new (place) slot_type;
    made->home = memory_;
    return made;
  }
  // Ends `part`, and wipes the memory that it lay in.
  template <class T>
  static void wipe_out(std::optional<T>& part) noexcept {
    part.~optional();
    crypto::wipe_object(part);
    ::new (static_cast<void*>(&part)) std::optional<T>;
  }
  // Ends the slot's connection and wipes what it had, now. The heap has the slot back, its `in`
  // wiped too, when no read has that: now, or when the system lets go of one.
  void give_slot(slot_type* sl) noexcept {
    wipe_out(sl->state); // it refers to `conn`
    wipe_out(sl->conn);
    crypto::wipe(sl->out);
    crypto::wipe(sl->plain);
    crypto::wipe(sl->storage);
    --slots_in_use_;
    sl->when_free([](tls::input_owner* owner) noexcept {
      auto* const free = static_cast<slot_type*>(owner);
      crypto::wipe(free->in);
      alloc::arena_memory* const home = free->home;
      free->~slot_type();
      home->give(home->ctx, free, sizeof(slot_type), alignof(slot_type));
    });
  }

  // The admissions of the two accept loops (io::accept_policy): plain_policy's by the
  // budget's plain share, the busy 503 as http::serve's; tls_policy's by its secure share and
  // a TLS slot, closed at once past them.
  template <class Stream, class Timers, class Spawner, class Handler>
  struct plain_policy;
  template <class Timers, class Spawner, class Handler>
  struct tls_policy;
  // The connection tasks take the accept loop's stream (and reply) by reference and move
  // them into their frames before the first suspension (http::spawner): a refused frame
  // leaves them with the loop, which answers or closes (decision 0124).
  template <class Stream, class Timers>
  static vtr::task<void> reject_plain(std::allocator_arg_t, Frames&, Stream&& in, Timers& t,
                                      vtr::lease&& reply_in, const http::server_config& cfg,
                                      http::server_stats& st);
  template <class Stream, class Timers, class Handler>
  static vtr::task<void> run_plain(std::allocator_arg_t, Frames& f, Stream&& in, Timers& t,
                                   buffer_pool& cp, buffer_pool& rp, Handler& h,
                                   const http::server_config& cfg, http::server_stats& st,
                                   https_server& self, io::cancel_token stop);
  // With the event log, a connection it follows (delivery.hpp): its operation started, from
  // `peer` (the stream's, when it knows it), its sends watched on `transport` (the TCP stream
  // under it); connection_ended ends both.
  template <class Stream>
  void connection_started(connection_watch& conn, Stream& transport, bool secure) const noexcept;
  void connection_ended(connection_watch& conn) const noexcept;
  // `h` for one connection the event log follows: its with_connection copy, when it has one
  // (a logged_handler), else a copy of it.
  template <class Handler>
  static Handler handler_for(Handler& h, connection_watch& conn) noexcept {
    if constexpr (requires { h.with_connection(conn); })
      return h.with_connection(conn);
    else
      return h;
  }
  // The handler run_tls serves: the copy for its connection when the event log follows it,
  // else `h`.
  template <class Handler>
  static Handler& handler_of(Handler& /*h*/, std::optional<Handler>& copy) noexcept {
    return *copy;
  }
  template <class Handler, class None>
  static Handler& handler_of(Handler& h, None& /*no copy*/) noexcept {
    return h;
  }
  template <class Timers, class Handler>
  static vtr::task<void> run_tls(std::allocator_arg_t, Frames& f, stream_type&& in, slot_type& sl,
                                 https_server& self, Timers& t, buffer_pool& cp, buffer_pool& rp,
                                 Handler& h, const http::server_config& cfg, http::server_stats& st,
                                 io::cancel_token stop);

  crypto::hmac_drbg drbg_;  // the handshakes' randomness, reseeded from the entropy source
  const tls_signer signer_; // the leaf's key
  tls::server_config<Provider, tls_signer> tls_cfg_;
  time::duration timeout_;
  connection_budget budget_{};
  https_stats stats_{};
  [[no_unique_address]] Reports reports_{};   // set by report_to
  unsigned slots_in_use_ = 0;                 // TLS slots taken and not given back
  [[no_unique_address]] Versions versions_{}; // their configs and counters
  // The request arenas' memory, serve()'s; its heap (`take`, `give`) holds the TLS slots.
  alloc::arena_memory* memory_ = nullptr;
};

} // namespace vtr::web_host

#include <vtr/web_host/detail/https_server.hpp>

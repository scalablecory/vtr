// The M1 web application, written once against capabilities the composition root
// supplies (decision 0009: static composition). It answers mDNS for its host name and serves
// HTTP/1.1 with a greeting and its uptime. Network configuration is itself a capability:
// a composition that owns addressing (native stack) provides configure_network() and the
// app runs it alongside; one where the OS owns addressing (Linux sockets) provides none,
// and no DHCP code is instantiated.
//
// Env requirements:
//   timers()      an io::timer_service (also the clock for uptime)
//   spawner()     an http::spawner for connection tasks
//   http_listener()  an io::stream_listener
//   mdns_socket() an io::datagram_socket on port 5353, joined to 224.0.0.251
//   address()     the interface's current IPv4 address (any() while unconfigured)
//   conn_pool(), resp_pool(), mdns_pool()   buffer pools
//   name()        the composition's name, hostname()   the mDNS host label
//   rng()         a random::generator keyed from the platform entropy source
//   optional: configure_network(stop) -> task<void>
//   optional: unix_time() -> std::int64_t, a wall clock (then responses carry Date)
//   optional: discard_listener(), chargen_listener()   io::stream_listeners on ports 9 and
//             19; the app then serves TCP discard and chargen (bulk.hpp)
//   optional: report_counters(emit)   the composition's own counters (report.hpp), after
//             the app's in counters()
//   optional: static constexpr bool stats_route = true   serve counters() as text at
//             /stats (without it the route and its code are not in the binary)
//   optional: https(), https_listener()   the TLS builds (https.hpp): HTTPS on the second
//             listener beside plain HTTP on http_listener(), one connection budget for both,
//             and both advertised with DNS-SD; without them no TLS code is instantiated
#pragma once

#include "bulk.hpp"
#include "report.hpp"

#include <type_traits>
#include <vtr/coro/when_all.hpp>
#include <vtr/http/server.hpp>
#include <vtr/mdns/responder.hpp>

namespace web_app {

using namespace vtr;

// HTTP connections served at once.
inline constexpr unsigned max_http_connections = 32;
// Connections over that limit closing gracefully at once (a 503, then their request
// drained, so the close is not a reset); more are answered and closed at once.
inline constexpr unsigned lingering_rejections = 2;
// Bulk sessions served at once, per service (discard, chargen).
inline constexpr unsigned max_bulk_sessions = 2;
// Accept loops, each with a backoff timer: HTTP and the two bulk services, and in the TLS
// builds (https.hpp) HTTPS beside HTTP.
#ifdef VTR_WEB_APP_TLS
inline constexpr std::size_t accept_loops = 4;
#else
inline constexpr std::size_t accept_loops = 3;
#endif
// Timers the app can hold armed at once: a deadline per HTTP connection (a read or a send,
// never both; in the TLS builds a TLS connection's handshake deadline comes before its HTTP
// ones, never beside them, and the connections of both listeners together are
// max_http_connections), per lingering rejection (both kinds of build) and per bulk
// session, one backoff per accept loop, the mDNS responder's and the DHCP client's one
// each, and the compositions' own loops (link monitor, lease report, counters), with room
// to spare. Every composition sizes its executor's heap with `executor_timers`, so no
// deadline the app relies on fails to arm.
inline constexpr std::size_t timers_needed =
    max_http_connections + lingering_rejections + 2 * max_bulk_sessions + accept_loops + 2 + 8;
inline constexpr std::size_t executor_timers = 256;
static_assert(timers_needed <= executor_timers);

// Coroutine frames of the HTTP connections (and lingering rejections), the bulk sessions
// and the mDNS responder (in the TLS builds also a TLS connection's own: run_tls, and
// tls-stream's handshake, fill_input, and a read or write with wait_for_pump, at most four
// at once beside its HTTP connection's; the stream's pump takes its starter frame from the
// platform default):
// fixed blocks in three size classes, O(1), sized for every connection at its deepest
// (README: frames per request). The DHCP client, built by the composition before the app,
// and the app's own few long-lived tasks use the platform default.
// A frame that fits no free block comes from the default allocator and is counted
// (frames.fallbacks in /stats); the composition tests require none. Frame sizes depend on
// the compiler: GCC 14 (m1_sim_exhaustion, every connection busy) keeps each coroutine
// separate, 105 small blocks, 2 medium and 33 of 4 KiB at once, the largest 2448 B (a
// connection's outermost frame, holding its state); Clang 20 -O2 (the UEFI image) elides
// the callees' frames into the caller's (HALO), so a connection is one frame of 14.5 KiB.
// A class that is full hands its frames up to the next, so both fit. The TLS frames are not
// counted separately: a TLS connection is one of max_http_connections, and its own frames
// share the headroom of the 512-byte class (4 per user). Measured in the TLS twin
// (m1_sim_https, m1_sim_https_budget, m1_sim_https_vanishing): no fallback; with all 24
// TLS connections in their HTTP phase at once (m1_sim_https_keyupdate, clang 20 -O2) the
// 16 KiB class peaked at 25 of 40, the 4 KiB at 25, the 512-byte at 73 of 160, the
// largest frame 16,320 B (review M4RR-6).
inline constexpr std::size_t frame_users =
    max_http_connections + lingering_rejections + 2 * max_bulk_sessions + 2;
using frame_pools =
    frame_pool_set<fixed_frame_pool<512, 4 * frame_users>, fixed_frame_pool<1024, frame_users>,
                   fixed_frame_pool<4096, frame_users>, fixed_frame_pool<16384, frame_users>>;

template <class Env>
struct app;

template <class Env>
concept has_stats_route = requires { requires Env::stats_route; };

// An env that reports every address change (calling app::address_changed()) sets
// `address_events`; the responder then never polls the address, and an idle image takes
// no wakeups for it.
template <class Env>
concept has_address_events = requires { requires Env::address_events; };

// A TLS build (https.hpp): the env serves HTTPS on https_listener() beside plain HTTP.
template <class Env>
concept has_https = requires(Env& e) {
  e.https();
  e.https_listener();
};

// An env with on_mdns_state(state, hostname) is told of the responder's state changes
// (boot milestones); without it the responder's observer compiles away.
template <class Env>
struct env_observer {
  Env* env;
  void state_changed(mdns::state s, const char* name) noexcept { env->on_mdns_state(s, name); }
};
template <class Env>
using mdns_observer = std::conditional_t<requires(Env& e) { e.on_mdns_state(mdns::state{}, ""); },
                                         env_observer<Env>, mdns::no_observer>;

template <class Timers, class Env>
struct greeting {
  Timers* timers;
  time::instant started;
  const char* composition;
  const char* const* hostname; // the responder's current label (it may be renamed)
  std::uint64_t served = 0;
  Env* env = nullptr;
  app<Env>* owner = nullptr;

  // Only where the composition has a wall clock; the server then sends Date.
  std::int64_t unix_time() const noexcept
    requires requires(Env& e) { e.unix_time(); }
  {
    return env->unix_time();
  }

  void operator()(const http::request& rq, http::response& rs) {
    ++served;
    // GET and HEAD only (RFC 9110 9.1): 405 with Allow for the other standard methods,
    // 501 for the rest.
    if (const std::string_view m = rq.method(); m != "GET" && m != "HEAD") {
      constexpr std::string_view known[] = {"POST",  "PUT",     "DELETE", "CONNECT",
                                            "TRACE", "OPTIONS", "PATCH"};
      bool is_known = false;
      for (std::string_view k : known)
        is_known |= k == m;
      rs.status = is_known ? 405 : 501;
      if (is_known)
        rs.add_field("Allow", "GET, HEAD");
      rs.write(is_known ? "method not allowed\n" : "not implemented\n");
      return;
    }
    if constexpr (has_stats_route<Env>) {
      if (rq.path() == "/stats") {
        report::to_response out{&rs};
        owner->counters(out);
        if (!out.ok) // the response buffer is full: say so rather than end mid-line
          rs.write("\ntruncated\n");
        return;
      }
    }
    if (rq.path() != "/") {
      rs.status = 404;
      rs.write("not found\n");
      return;
    }
    const time::duration up = timers->now() - started;
    const std::uint64_t ms = static_cast<std::uint64_t>(up.ns / 1'000'000);
    rs.write("Hello from vtr!\nhost: ");
    rs.write(*hostname);
    rs.write(".local\ncomposition: ");
    rs.write(composition);
    rs.write("\nuptime_ms: ");
    rs.write_number(ms);
    rs.write("\nrequests: ");
    rs.write_number(served);
    rs.write("\n");
  }
};

template <class Env>
io::ipv4_address address_of(void* ctx) noexcept {
  return static_cast<Env*>(ctx)->address();
}
template <class Env>
bool on_link_of(void* ctx, io::ipv4_address a) noexcept {
  return static_cast<Env*>(ctx)->on_link(a);
}

template <class Env>
struct app {
  using timers_type = std::remove_reference_t<decltype(std::declval<Env&>().timers())>;
  using socket_type = std::remove_reference_t<decltype(std::declval<Env&>().mdns_socket())>;

  explicit app(Env& e) noexcept
      : env(&e), responder(e.mdns_socket(), e.timers(), e.mdns_pool(), &address_of<Env>, &e,
                           mdns_config(e), make_observer(e), frame_storage),
        handler{&e.timers(), e.timers().now(), e.name(), &label, 0, &e, this} {
    label = responder.hostname();
    http_cfg.lingering_rejections = lingering_rejections;
  }

  static mdns::config mdns_config(Env& e) noexcept {
    random::generator& g = e.rng();
    mdns::config c{.seed = random::key{g.next(), g.next()}};
    c.hostname = e.hostname();
    if constexpr (requires { e.on_link(io::ipv4_address{}); })
      c.on_link = &on_link_of<Env>; // the native stack knows its subnet
    if constexpr (has_address_events<Env>)
      c.address_poll = time::duration::zero();
    return c;
  }
  static mdns_observer<Env> make_observer(Env& e) noexcept {
    if constexpr (std::is_same_v<mdns_observer<Env>, mdns::no_observer>)
      return {};
    else
      return {&e};
  }

  // The env calls this whenever the interface address may have changed (has_address_events).
  void address_changed() noexcept { responder.address_changed(); }

  static constexpr bool has_network =
      requires(Env& e, io::cancel_token t) { e.configure_network(t); };
  static constexpr bool has_bulk = requires(Env& e) {
    e.discard_listener();
    e.chargen_listener();
  };

  task<void> run(io::cancel_token stop) {
    if constexpr (has_network && has_bulk)
      co_await when_all(env->configure_network(stop), run_mdns(stop), run_http(stop),
                        run_bulk(stop, false), run_bulk(stop, true));
    else if constexpr (has_network)
      co_await when_all(env->configure_network(stop), run_mdns(stop), run_http(stop));
    else if constexpr (has_bulk)
      co_await when_all(run_mdns(stop), run_http(stop), run_bulk(stop, false),
                        run_bulk(stop, true));
    else
      co_await when_all(run_mdns(stop), run_http(stop));
  }

  // Bulk services: two sessions of each at a time, buffers from the connection pool.
  task<void> run_bulk(io::cancel_token stop, bool generate)
    requires has_bulk
  {
    if (generate)
      co_await serve_bulk(env->chargen_listener(), env->timers(), env->spawner(), env->conn_pool(),
                          chargen_stats, true, max_bulk_sessions, stop, frame_storage);
    else
      co_await serve_bulk(env->discard_listener(), env->timers(), env->spawner(), env->conn_pool(),
                          discard_stats, false, max_bulk_sessions, stop, frame_storage);
  }

  // The app's counters, then the composition's (report.hpp).
  template <class Emit>
  void counters(Emit&& emit) {
    report::http(emit, http_stats);
    report::mdns(emit, responder.stats());
    const report::counter f[] = {
        {"allocated", frame_storage.allocations()},
        {"fallbacks", frame_storage.fallbacks()},
        vtr::telemetry::gauge("in_use", frame_storage.in_use()),
        vtr::telemetry::peak("largest", frame_storage.largest()),
        vtr::telemetry::peak("high_water_512", frame_storage.pool<0>().high_water()),
        vtr::telemetry::peak("high_water_1k", frame_storage.pool<1>().high_water()),
        vtr::telemetry::peak("high_water_4k", frame_storage.pool<2>().high_water()),
        vtr::telemetry::peak("high_water_16k", frame_storage.pool<3>().high_water())};
    emit("frames", std::span<const report::counter>(f));
    if constexpr (has_bulk) {
      const report::counter b[] = {
          {"discard_sessions", discard_stats.sessions},
          {"discard_bytes", discard_stats.bytes},
          {"chargen_sessions", chargen_stats.sessions},
          {"chargen_bytes", chargen_stats.bytes},
          {"rejected", discard_stats.rejected + chargen_stats.rejected},
          {"bulk_timeouts", discard_stats.timeouts + chargen_stats.timeouts},
          {"bulk_accept_errors", discard_stats.accept_errors + chargen_stats.accept_errors}};
      emit("bulk", std::span<const report::counter>(b));
    }
    if constexpr (has_https<Env>)
      env->https().report(emit);
    if constexpr (requires { env->report_counters(emit); })
      env->report_counters(emit);
  }

  // The HTTP server is advertised with DNS-SD (RFC 6763, decision 0044) as `_http._tcp`
  // under the host label, so a browser (avahi-browse, dns-sd -B) finds it; a TLS build
  // advertises its HTTPS server as `_https._tcp` too.
  task<void> run_mdns(io::cancel_token stop) {
    services[0].instance = env->hostname();
    services[0].port = env->http_listener().local_endpoint().port();
    if constexpr (has_https<Env>) {
      services[1].instance = env->hostname();
      services[1].port = env->https_listener().local_endpoint().port();
    }
    if (!responder.set_services(std::span<const mdns::service>(services)))
      vtr::panic("web-app: the HTTP service cannot be advertised (hostname over 63 bytes, "
                 "or its records do not fit a pool buffer)");
    co_await responder.run(stop);
  }
  task<void> run_http(io::cancel_token stop) {
    if constexpr (has_https<Env>)
      co_await env->https().serve(env->http_listener(), env->https_listener(), env->timers(),
                                  env->spawner(), env->conn_pool(), env->resp_pool(), handler,
                                  http_cfg, http_stats, stop, frame_storage);
    else
      co_await http::serve(env->http_listener(), env->timers(), env->spawner(), env->conn_pool(),
                           env->resp_pool(), handler, http_cfg, http_stats, max_http_connections,
                           stop, frame_storage);
  }

  Env* env;
  frame_pools frame_storage; // before the users below
  static constexpr std::byte http_txt[] = {std::byte{6},   std::byte{'p'}, std::byte{'a'},
                                           std::byte{'t'}, std::byte{'h'}, std::byte{'='},
                                           std::byte{'/'}};
  static constexpr std::size_t service_count = has_https<Env> ? 2 : 1;
  std::array<mdns::service, service_count> services = make_services();
  static constexpr std::array<mdns::service, service_count> make_services() noexcept {
    if constexpr (service_count == 2)
      return {mdns::service{nullptr, "_http._tcp", 0, http_txt},
              mdns::service{nullptr, "_https._tcp", 0, http_txt}};
    else
      return {mdns::service{nullptr, "_http._tcp", 0, http_txt}};
  }
  mdns::responder<socket_type, timers_type, mdns_observer<Env>, frame_pools, service_count>
      responder;
  const char* label = nullptr;
  greeting<timers_type, Env> handler;
  http::server_config http_cfg{};
  http::server_stats http_stats{};
  bulk_stats discard_stats{}, chargen_stats{};
};

} // namespace web_app

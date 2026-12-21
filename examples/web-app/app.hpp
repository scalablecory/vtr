// The M1 web application, written once against capabilities the composition root
// supplies (decision 0009: static composition). It answers mDNS for its host name and serves
// HTTP/1.1 with a greeting and its uptime, its routes a web::routes table (greeting_api,
// stats_api). Network configuration is itself a capability:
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
//             19; the app then serves TCP discard and chargen (<vtr/web_host/bulk.hpp>)
//   optional: report_counters(emit)   the composition's own counters (report.hpp), after
//             the app's in counters()
//   optional: static constexpr bool stats_route = true   serve counters() as text at
//             /stats (without it the route and its code are not in the binary)
//   optional: https(), https_listener()   the TLS builds (https.hpp): HTTPS on the second
//             listener beside plain HTTP on http_listener(), one connection budget for both,
//             and both advertised with DNS-SD; without them no TLS code is instantiated
//   optional: static constexpr bool waits_for_buffers = true   the HTTP and HTTPS listeners
//             carry their buffers' sources (web_host::waiting_buffers, decision 0123), whose
//             pools are conn_pool() and resp_pool(): connections wait for a buffer
#pragma once

#include "report.hpp"

#include <concepts>
#include <exception>
#include <string_view>
#include <type_traits>
#include <vtr/coro/when_all.hpp>
#include <vtr/http/server.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/web/router.hpp>
#include <vtr/web_host/bulk.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/waiting_config.hpp>

namespace web_app {

using namespace vtr;

// HTTP connections served at once.
inline constexpr unsigned max_http_connections = 32;
// Connections over that limit closing gracefully at once (a 503, then their request
// drained, so the close is not a reset); more are answered and closed at once.
inline constexpr unsigned lingering_rejections = 2;
// Bulk sessions served at once, per service (discard, chargen): the host's.
inline constexpr unsigned max_bulk_sessions = vtr::web_host::bulk_sessions;
using vtr::web_host::bulk_stats;
// Accept loops, each with a backoff timer: HTTP and the two bulk services, and in the TLS
// builds (https.hpp) HTTPS beside HTTP.
#ifdef VTR_WEB_APP_TLS
inline constexpr std::size_t accept_loops = 4;
#else
inline constexpr std::size_t accept_loops = 3;
#endif
// Timers need no sizing: the executor's timer heap is intrusive (decision 0093), each
// timer in the frame or operation that waits on it, so arming one cannot fail.

// Coroutine frames, every one of the app's: the HTTP connections (and lingering
// rejections), the bulk sessions, the mDNS responder and, in the TLS builds, a TLS
// connection's own. They come from the default pool (decision 0113 item 9), whose per-CPU
// buckets grow from the pages as connections come and give empty chunks back as they go,
// like the DHCP client's and the platform's; there is no pool of fixed frame classes to
// size. A frame is at most a connection's outermost one (Clang 20 -O2 elides a
// connection's callees into it, HALO: about 16 KiB with TLS), inside the pool's buckets.
// The connection limits bound how many are live. `frames.*` in /stats is the pool's
// counters on the running core (report_frames).
using frame_source = alloc::default_pool;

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

// The server's settings: with an env that waits for its buffers, waiting_config, whose
// write_timeout leaves a stalled upload its 408; http's defaults otherwise.
template <class Env>
struct http_settings {
  using type = http::server_config;
  static constexpr type defaults() noexcept { return {}; }
};
template <class Env>
  requires requires { requires Env::waits_for_buffers; }
struct http_settings<Env> {
  using type = web_host::waiting_config;
  static type defaults() noexcept { return type::derived_from(http::server_config{}); }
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

// The greeting at "/": the host label, the composition, the uptime and the requests
// served (every request the server handed over, refused ones included).
template <class Timers>
struct greeting {
  Timers* timers;
  time::instant started;
  const char* composition;
  const char* const* hostname; // the responder's current label (it may be renamed)
  std::uint64_t served = 0;    // incremented by front, before routing

  void hello(http::response& rs) {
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

// The counters at "/stats" (has_stats_route): `Owner::counters` (app's: the app's, then
// the composition's; uefi.cpp's own on the UEFI web host).
template <class Owner>
struct stats_page {
  Owner* owner;

  void show(http::response& rs) {
    report::to_response out{&rs};
    owner->counters(out);
    if (!out.ok) // the response buffer is full: say so rather than end mid-line
      rs.write("\ntruncated\n");
  }
};

// Stands in for stats_page where the build has no /stats route: no field, no code.
struct no_stats_page {
  template <class Owner>
  constexpr explicit no_stats_page(Owner*) noexcept {}
};

// An env with unix_time() has a wall clock: the router then has one too (env_clock, a state
// object that is a web::date_source), and responses carry Date.
template <class Env>
concept has_wall_clock = requires(const Env& e) {
  { e.unix_time() } -> std::same_as<std::int64_t>;
};

// The env's wall clock as the router's state object.
template <class Env>
struct env_clock {
  const Env* env;
  std::int64_t unix_time() const noexcept { return env->unix_time(); }
};

// Stands in for env_clock where the env has no wall clock: no field, no code.
struct no_clock {
  template <class Env>
  constexpr explicit no_clock(const Env*) noexcept {}
};

// The routes (web::routes, decision 0101): "/" and, in a build with has_stats_route,
// "/stats". The router answers HEAD from the GET routes, 405 with "Allow: GET, HEAD" for
// another standard method on a routed path, 501 for a method no standard defines, 200 with
// Allow for OPTIONS *, and 404 for any other path.
template <class Timers>
using greeting_api = web::routes<web::get<"/", &greeting<Timers>::hello>>;
template <class Timers, class Owner>
using stats_api = web::routes<web::get<"/", &greeting<Timers>::hello>,
                              web::get<"/stats", &stats_page<Owner>::show>>;
// The router over `Api` and `S...`, with the env's clock after them where it has one.
template <class Api, class Env, class... S>
using router_over = std::conditional_t<has_wall_clock<Env>, web::router<Api, S..., env_clock<Env>>,
                                       web::router<Api, S...>>;
template <class Timers, class Env>
using router_for = std::conditional_t<
    has_stats_route<Env>,
    router_over<stats_api<Timers, app<Env>>, Env, greeting<Timers>, stats_page<app<Env>>>,
    router_over<greeting_api<Timers>, Env, greeting<Timers>>>;
// The router of an owner other than app (uefi.cpp's, which has no wall clock): the greeting
// and, with `Stats`, `Owner`'s stats page.
template <class Timers, class Owner, bool Stats>
using owner_router =
    std::conditional_t<Stats,
                       web::router<stats_api<Timers, Owner>, greeting<Timers>, stats_page<Owner>>,
                       web::router<greeting_api<Timers>, greeting<Timers>>>;

// The frames' source's counters, as `frames.*`: the default pool's on the running core
// (every block it serves, frames and the rest): blocks allocated, those above its largest
// bucket (sent to the pages), blocks in use now, and the largest asked for.
template <class Emit>
void report_frames(Emit&& emit) {
  const alloc::pool_stats s = frame_source::stats();
  const std::uint64_t allocated = s.allocations + s.large, freed = s.frees + s.large_frees;
  const report::counter f[] = {
      {"allocated", allocated},
      {"large", s.large},
      vtr::telemetry::gauge("in_use", allocated > freed ? allocated - freed : 0),
      vtr::telemetry::peak("largest", s.largest)};
  emit("frames", std::span<const report::counter>(f));
}

// The bulk services' counters, as `bulk.*`.
template <class Emit>
void report_bulk(Emit&& emit, const bulk_stats& discard, const bulk_stats& chargen) {
  const report::counter b[] = {
      {"discard_sessions", discard.sessions},
      {"discard_bytes", discard.bytes},
      {"chargen_sessions", chargen.sessions},
      {"chargen_bytes", chargen.bytes},
      {"rejected", discard.rejected + chargen.rejected},
      {"bulk_timeouts", discard.timeouts + chargen.timeouts},
      {"bulk_accept_errors", discard.accept_errors + chargen.accept_errors}};
  emit("bulk", std::span<const report::counter>(b));
}

// The handler the server is given: counts the request for the greeting and hands it to the
// router, whose wall clock (where the env has one) it passes on, so the server sends Date.
template <class Router>
struct front {
  Router router;
  std::uint64_t* served; // the greeting's count

  void operator()(const http::request& rq, http::response& rs) {
    ++*served;
    router(rq, rs);
  }
  // Counted by the router (router_stats::failures); never suspends or throws.
  void on_failure(const http::request_head& head, const std::exception* thrown) noexcept {
    router.on_failure(head, thrown);
  }
  std::int64_t unix_time() const noexcept
    requires requires(const Router& r) { r.unix_time(); }
  {
    return router.unix_time();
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
  using router_type = router_for<timers_type, Env>;

  explicit app(Env& e) noexcept
      : env(&e), responder(e.mdns_socket(), e.timers(), e.mdns_pool(), &address_of<Env>, &e,
                           mdns_config(e), make_observer(e), frame_storage),
        hello{&e.timers(), e.timers().now(), e.name(), &label},
        handler{make_router(), &hello.served} {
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
  // The router over hello (and stats, and the clock): all are members, so it lives as the
  // app.
  router_type make_router() noexcept {
    if constexpr (has_stats_route<Env> && has_wall_clock<Env>)
      return router_type(hello, stats, clock);
    else if constexpr (has_stats_route<Env>)
      return router_type(hello, stats);
    else if constexpr (has_wall_clock<Env>)
      return router_type(hello, clock);
    else
      return router_type(hello);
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
      co_await web_host::serve_bulk(env->chargen_listener(), env->timers(), env->spawner(),
                                    env->conn_pool(), chargen_stats, true, max_bulk_sessions, stop,
                                    frame_storage);
    else
      co_await web_host::serve_bulk(env->discard_listener(), env->timers(), env->spawner(),
                                    env->conn_pool(), discard_stats, false, max_bulk_sessions, stop,
                                    frame_storage);
  }

  // The app's counters, then the composition's (report.hpp).
  template <class Emit>
  void counters(Emit&& emit) {
    report::http(emit, http_stats);
    report::mdns(emit, responder.stats());
    report_frames(emit);
    if constexpr (has_bulk)
      report_bulk(emit, discard_stats, chargen_stats);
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
                                  http_cfg, http_stats, stop, frame_storage, arena_pages);
    else
      co_await http::serve(env->http_listener(), env->timers(), env->spawner(), env->conn_pool(),
                           env->resp_pool(), handler, http_cfg, http_stats, max_http_connections,
                           stop, frame_storage, arena_pages);
  }

  Env* env;
  // The frames' source, passed to the services below: empty (the default pool is a
  // singleton), so it takes no space.
  [[no_unique_address]] frame_source frame_storage;
  // The request arenas' memory: pages of its default size from the heap, on demand.
  alloc::arena_memory arena_pages{};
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
  mdns::responder<socket_type, timers_type, mdns_observer<Env>, frame_source, service_count>
      responder;
  const char* label = nullptr;
  greeting<timers_type> hello; // "/" and the request count
  // "/stats" in a build with has_stats_route; nothing otherwise.
  [[no_unique_address]] std::conditional_t<has_stats_route<Env>, stats_page<app>, no_stats_page>
      stats{this};
  // The env's wall clock where it has one; nothing otherwise.
  [[no_unique_address]] std::conditional_t<has_wall_clock<Env>, env_clock<Env>, no_clock> clock{
      env};
  front<router_type> handler; // after hello, stats and clock, which its router refers to
  typename http_settings<Env>::type http_cfg = http_settings<Env>::defaults();
  http::server_stats http_stats{};
  bulk_stats discard_stats{}, chargen_stats{};
};

} // namespace web_app

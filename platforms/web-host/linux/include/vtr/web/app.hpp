// The Linux web host: `web::run<Api>(state...)` as a Linux process on io_uring kernel sockets
// (vtr::uring). The host's main (src/main.cpp) parses `--port N` (default 8080) and calls
// vtr::platform::app_main(), whose run serves `Api` on that port until SIGINT or SIGTERM, then
// returns 0 (1 when io_uring, the port or an option's socket is unavailable). The OS owns the
// address and the routes; a fetch resolves through the name servers of /etc/resolv.conf (at most
// three, read once at start: dns::parse_resolv_conf; its IPv4 ones, or with web::ipv6 those of both
// families) over dual-stack sockets, and connects over IPv4, or with web::ipv6 to the AAAA and A
// records' addresses interleaved, IPv6 first (decision 0108 item 33). Every secret and seed comes
// from getrandom(2); responses, plain and secure, carry Date from the realtime clock, or with
// web::ntp from the NTP clock once it is set. Hosted: the pools are static but the request arenas'
// pages (web_host::arena_pages, their size `--arena-page BYTES`), which live in run's frame with
// the rest for the process's life. Of the host options (decision 0104, <vtr/web_host/options.hpp>),
// passed among the state, this host serves web::https (<vtr/web/https.hpp>, decision 0103;
// `--https-port N` then replaces its port), web::ntp (<vtr/web/ntp.hpp>: the service on kernel UDP
// sockets, its name resolved through resolv.conf's servers; it sets no system clock) and
// web::event_log (<vtr/web/log.hpp>: the host's events on stderr, coloured when it is a terminal
// and NO_COLOR is unset; each request and DNS answer, and each TLS handshake with web::https) and
// web::ipv6 (<vtr/web/ipv6.hpp>: each port's listener one dual-stack socket, IPv4 clients seen
// mapped; NTP and fetches over IPv6 too; the OS owns the addresses), web::mdns (<vtr/web/mdns.hpp>:
// the responder on the interface of `--interface IF` or the default route, port 5353 shared with
// avahi, the ready line once the name is served; decision 0108 item 30) and web::test_services
// (<vtr/web/test_services.hpp>: discard and chargen; without the right to listen on ports 9 and 19
// run returns 1). web::link_local is accepted and needs nothing here (the OS owns the addresses,
// link-local ones included), and web::zoned_display too (the process has no display).
// web::connection_limit sets the connections served at once over every port; without it as many
// are as the process may have descriptors for (served_connections). The kernel owns the TCP tables.
#pragma once

#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/multishot.hpp>
#include <vtr/uring/net.hpp>
#include <vtr/uring/net6.hpp>
#include <vtr/uring/ring.hpp>
#include <vtr/web/errors.hpp>
#include <vtr/web_host/application.hpp>
#include <vtr/web_host/arena_pages.hpp>
#include <vtr/web_host/hosted_symbols.hpp>
#include <vtr/web_host/metrics_fill.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/reported_resolver.hpp>
#include <vtr/web_host/request_counts.hpp>
#include <vtr/web_host/request_log.hpp>

namespace vtr::platform {
// The application file's entry, which calls web::run; main calls it.
int app_main() noexcept;
} // namespace vtr::platform

namespace vtr::web {

struct h2;            // <vtr/web/h2.hpp>
struct h3;            // <vtr/web/h3.hpp>
struct mdns;          // <vtr/web/mdns.hpp>
struct ipv6;          // <vtr/web/ipv6.hpp>
struct link_local;    // <vtr/web/link_local.hpp>
struct zoned_display; // <vtr/web/zoned_display.hpp>
struct stability;     // <vtr/web/stability.hpp>

namespace linux_host {
// A resolver over IPv4 sockets (the NTP part's without web::ipv6), and one over dual-stack
// sockets (the NTP part's with it, and the fetcher's), asking IPv6 servers and IPv4 ones
// at their mapped addresses.
using resolver_type = dns::resolver<uring::legacy::udp_socket_source, exec::executor, 4>;
using resolver6_type = dns::resolver<uring::legacy::udp6_socket_source, exec::executor, 4>;

// The fetcher's lookups (decision 0108 item 33): the dual-stack resolver's, each answer
// reported through a hook (reports.hpp), AAAA asked only when the run serves web::ipv6.
// web::fetcher's type cannot depend on the options, so the run chooses at start: without
// web::ipv6 an AAAA question is no_data, neither asked nor reported, and the dual-stack
// connector reaches the A records alone (over IPv4, mapped).
class fetch_resolver {
public:
  using endpoint = io::ipv6_endpoint;
  // `resolver` must outlive this.
  explicit fetch_resolver(resolver6_type& resolver) noexcept : reported_(resolver) {}
  // Whether AAAA questions are asked (the run: with web::ipv6).
  void ask_aaaa(bool ask) noexcept { aaaa_ = ask; }
  // Where the answers go from now on (the run, once its event log is built).
  void report_to(const web_host::dns_hook& hook) noexcept { reported_.report_to(hook); }
  // As dns::resolver::resolve, through the reporting resolver.
  vtr::task<dns::result> resolve(const char* name, std::uint16_t type, io::cancel_token stop) {
    if (type == dns::type_aaaa && !aaaa_)
      return unasked();
    return reported_.resolve(name, type, stop);
  }

private:
  static vtr::task<dns::result> unasked() {
    dns::result none;
    none.code = dns::status::no_data;
    none.type = dns::type_aaaa;
    co_return none;
  }

  web_host::reported_resolver<resolver6_type, web_host::dns_hook> reported_;
  bool aaaa_ = false; // set by ask_aaaa
};
using connector_type =
    dns::connector<fetch_resolver, uring::legacy::tcp6_stream_source, exec::executor>;

// The host's options, from the command line (main sets them before app_main).
struct options {
  std::uint16_t port = 8080;
  std::uint16_t https_port = 0;    // 0: the application's web::https::port
  const char* interface = nullptr; // web::mdns's interface; nullptr: the default route's
  // The request arenas' page size (web_host::arena_pages; --arena-page).
  std::uint32_t arena_page_bytes = web_host::default_arena_page_bytes;
  // The resolvers' timeout (dns::config::timeout; --dns-timeout-ms); 0: its default.
  std::uint32_t dns_timeout_ms = 0;
  // HTTP/3's connections at once (web::h3::connections; --h3-connections); 0: the
  // application's.
  unsigned h3_connections = 0;
};
inline options settings;

// SIGINT and SIGTERM blocked and read from a signalfd on the ring (src/main.cpp). Exits
// the process when the signals cannot be blocked.
void install_signals();
// The descriptors the host keeps besides its connections and its two listeners: the ring,
// the standard streams, the signalfd, the mDNS, NTP and resolver sockets and the event
// log's output, with room to spare.
inline constexpr unsigned descriptor_reserve = 64;
// The descriptors `connections` take: the connections, the two served listeners, each
// listener's multishot accept queue (it holds up to `connections` the server has not taken
// yet, and one more while it closes an overflow: uring/multishot.hpp, its test "a queue of
// `limit` connections needs `limit` descriptors"), and descriptor_reserve.
constexpr unsigned long long descriptors_needed(unsigned connections) noexcept {
  return 2ull + descriptor_reserve + connections + 2 * (connections + 1ull);
}
// Makes EMFILE unreachable by configuration (decision 0124): raises RLIMIT_NOFILE's soft
// limit to its hard limit, then exits the process (status 2, with a message naming
// web::connection_limit) when the limit cannot hold descriptors_needed(connections), so the
// connection limit's 503 answers before accept could fail.
void reserve_descriptors(unsigned connections) noexcept;
// Descriptors that a host without a connection limit keeps free besides descriptor_reserve:
// a connection past those it can hold is accepted on one of them, told 503 and closed.
inline constexpr unsigned refusal_descriptors = 64;
// The connections that RLIMIT_NOFILE (raised as reserve_descriptors does) has room for; exits
// the process (status 2, with a message) when that is none.
unsigned connections_by_descriptors() noexcept;
// The connections a host with these options serves at once: web::connection_limit's, or
// without one as many as it has descriptors for. Nothing is reserved for them in advance.
template <class... Options>
unsigned served_connections(std::tuple<const Options&...> options) noexcept {
  if constexpr (web_host::has_option<connection_limit, Options...>)
    return web_host::connection_limit_of(options);
  else
    return connections_by_descriptors();
}
// Cancels `stop` when SIGINT or SIGTERM arrives; when the read fails the signals are
// unblocked, so they end the process the default way.
vtr::task<void> watch_signals(uring::ring& ring, io::cancel_source& stop);
// A key from getrandom(2); exits the process when it fails.
random::key new_key();
// A resolver's config on this host (web::ntp's and the fetcher's): a key from new_key, and
// settings.dns_timeout_ms (--dns-timeout-ms) as its timeout when given.
inline dns::config resolver_config() {
  dns::config c{.seed = new_key()};
  if (settings.dns_timeout_ms != 0)
    c.timeout = time::milliseconds(settings.dns_timeout_ms);
  return c;
}
// The IPv4 name servers of /etc/resolv.conf, in order, into `out`: how many (0 when the
// file cannot be read).
std::size_t system_name_servers(std::span<io::ipv4_address> out) noexcept;
// Its name servers of both families, IPv4 ones mapped, link-local ones skipped
// (dns::parse_resolv_conf), likewise.
std::size_t system_name_servers(std::span<io::ipv6_address> out) noexcept;

// What a dual-stack resolver asks: with web::ipv6 (`v6`) every name server of
// /etc/resolv.conf, in the file's order (decision 0108 item 33), else its IPv4 ones,
// mapped; each at the DNS port, into `out`: how many.
inline std::size_t dual_name_servers(bool v6, std::span<io::ipv6_endpoint, 3> out) noexcept {
  std::size_t count = 0;
  if (v6) {
    io::ipv6_address found[3];
    count = system_name_servers(std::span<io::ipv6_address>(found));
    for (std::size_t i = 0; i < count; ++i)
      out[i] = {found[i], dns::server_port};
  } else {
    io::ipv4_address found[3];
    count = system_name_servers(std::span<io::ipv4_address>(found));
    for (std::size_t i = 0; i < count; ++i)
      out[i] = {io::ipv6_address::mapped(found[i]), dns::server_port};
  }
  return count;
}

// The system's realtime clock (clock_gettime(2)), a web::date_source: `run` binds it after
// the application's state objects, so the router has a wall clock and every response
// carries Date (RFC 9110 6.6.1). A state object of the application's own that is a
// date_source comes first and wins.
struct realtime_clock {
  [[nodiscard]] std::int64_t unix_time() const noexcept;
};
} // namespace linux_host

// What an application's handler names to fetch from another web server (fetch.hpp), with
// the event log's hook whether or not the set has the event log: a handler names the type
// before the options are seen.
using fetcher = basic_fetcher<linux_host::connector_type, exec::executor, fetch_hook>;
// The name a handler takes with web::ipv6 on the hosts whose IPv6 fetcher is a type of its
// own (sim, UEFI); here the one fetcher is dual-stack, so both names are one type.
using fetcher6 = fetcher;
// The error page an application opts into by passing one among its state (errors.hpp,
// decision 0105): its trace named by the process's exported symbols (vtr_app exports them).
using error_page = basic_error_page<web_host::hosted_symbols>;
// The same page for a program that is to hold none of its source's text (errors.hpp).
using error_page_without_source = basic_error_page_without_source<web_host::hosted_symbols>;

namespace linux_host {

// The fetcher and what it stands on: the resolver over dual-stack kernel UDP sockets, the
// connector over dual-stack kernel TCP (AAAA and A with web::ipv6, `v6`; A alone without:
// fetch_resolver), the client's own pool.
struct fetch_parts {
  fetch_parts(uring::ring& ring, exec::executor& ex, bool v6)
      : sockets(uring::udp6_socket_source{&ring}), streams(uring::tcp6_stream_source{&ring}),
        resolver(sockets, ex, resolver_pool, resolver_config()), lookups(resolver),
        connector(lookups, streams, ex), fetch(connector, ex, client_pool) {
    lookups.ask_aaaa(v6);
    io::ipv6_endpoint servers[3];
    const std::size_t count = dual_name_servers(v6, servers);
    resolver.set_servers(std::span(servers, count));
    if (count == 0)
      std::fprintf(stderr, "no %sname server in /etc/resolv.conf: fetches fail\n",
                   v6 ? "" : "IPv4 ");
  }
  // From the system pages as they are used (decision 0113 item 7).
  paged_buffer_pool<> resolver_pool{2048};
  paged_buffer_pool<> client_pool{8192}; // two per get: request and response
  uring::legacy::udp6_socket_source sockets;
  uring::legacy::tcp6_stream_source streams;
  resolver6_type resolver;
  fetch_resolver lookups; // the event log's DNS hook set by run_with
  connector_type connector;
  fetcher fetch;
};
// No fetcher: the table takes none.
struct no_fetch_parts {
  no_fetch_parts(uring::ring&, exec::executor&, bool /*v6*/) noexcept {}
};

// Every connection's input and response buffers, from the system pages as connections take
// them and given back with one spare (decision 0113 item 7); the connection limit bounds
// them.
inline paged_buffer_pool<> conn_pool{16384};
inline paged_buffer_pool<> resp_pool{4096};

// A listening socket: with web::ipv6 (`V6`) one dual-stack socket per port (decision 0108
// item 14: IPv4 clients seen mapped, IPV6_V6ONLY off), else an IPv4 one.
template <bool V6>
using socket_listener_type = std::conditional_t<V6, uring::tcp6_listener, uring::tcp_listener>;
// The test services' listeners' type: one accept request per connection.
template <bool V6>
using listener_type = io::legacy_listener<socket_listener_type<V6>>;
// The HTTP and HTTPS listeners' type: one multishot accept request, the connections no
// accept waits for queued up to the connection limit (uring/multishot.hpp).
template <bool V6>
using served_listener_type =
    io::legacy_listener<uring::multishot_listener<socket_listener_type<V6>>>;
// A served listener on every address of the host, on `port`, queueing at most `limit`
// connections. Without Nagle's algorithm, which would hold an answer's last segment until the
// client's delayed ACK (decision 0022): set here, since io::no_delay finds no option to set on
// this listener's streams, which take it from the listener.
template <bool V6>
io::result<served_listener_type<V6>> listen_on(uring::ring& ring, std::uint16_t port,
                                               std::uint32_t limit) {
  // The system's most (net.core.somaxconn cuts it): a client past it waits a second.
  constexpr int backlog = std::numeric_limits<int>::max();
  const uring::tcp_options options{.nodelay = true};
  return io::legacy_open([&] {
    if constexpr (V6)
      return uring::multishot_listener<uring::tcp6_listener>(
          uring::tcp6_listener::listen(ring, io::ipv6_endpoint{io::ipv6_address::any(), port},
                                       backlog, options),
          limit);
    else
      return uring::multishot_listener<uring::tcp_listener>(
          uring::tcp_listener::listen(ring, io::ipv4_endpoint{io::ipv4_address::any(), port},
                                      backlog, options),
          limit);
  });
}
// Requests `then` the time `after` past `stop`. No task: drain() doesn't wait for it. What it is
// given outlives it.
class after_stop : io::cancel_registration {
public:
  after_stop(exec::executor& ex, io::cancel_token stop, io::cancel_source& then,
             time::duration after) noexcept
      : ex_(&ex), then_(&then), after_(after) {
    (void)stop.register_callback(*this, &stopped);
  }
  after_stop(const after_stop&) = delete;
  after_stop& operator=(const after_stop&) = delete;
  ~after_stop() { unregister(); }

private:
  static void stopped(io::cancel_registration* r) noexcept {
    auto* self = static_cast<after_stop*>(r);
    self->deadline_.emplace(*self->ex_, *self->then_, self->ex_->now() + self->after_);
  }
  exec::executor* ex_;
  io::cancel_source* then_;
  time::duration after_;
  std::optional<exec::executor::deadline> deadline_;
};
// The serving lines of `scheme` on `port`: 127.0.0.1's, and with web::ipv6 ::1's
// (hello_linux_test.py reads them: change both).
template <bool V6>
void print_serving(const char* scheme, std::uint16_t port) {
  std::printf("serving on %s://127.0.0.1:%u/\n", scheme, unsigned{port});
  if constexpr (V6)
    std::printf("serving on %s://[::1]:%u/\n", scheme, unsigned{port});
}

// Plain HTTP alone: the accept loop on the host's port, with the signal watcher, serving the
// options' connection limit at once.
struct plain_server {
  // The options are none but the event log, which the run serves, and the limit.
  template <class... Options>
  explicit plain_server(std::tuple<const Options&...> options) noexcept
      : connections_(served_connections(options)) {}
  // Nothing more to open.
  bool open(uring::ring&) noexcept { return true; }
  // Nothing of the ring's to give back.
  void close() noexcept {}
  void announce() const noexcept {}
  // Nothing of its own to report.
  template <class Reports>
  void report_to(const Reports& /*reports*/) noexcept {}
  template <class Listener, class Router>
  vtr::task<void> serve(uring::ring& ring, exec::executor& ex, Listener& listener, Router& router,
                        alloc::arena_memory& memory, io::cancel_source& stop,
                        io::cancel_token cut) {
    http::server_config cfg = web_host::server_config();
    cfg.cut = cut;
    ex.spawn(watch_signals(ring, stop));
    co_await http::serve(listener, ex, ex, conn_pool, resp_pool, router, cfg, stats_, connections_,
                         stop.token(), vtr::default_frames, memory);
  }
  // The server's counters (web::metrics reads them).
  [[nodiscard]] const http::server_stats& server_stats() const noexcept { return stats_; }

private:
  unsigned connections_;       // served at once (served_connections)
  http::server_stats stats_{}; // the server's, while serve runs
};

// No NTP part: the application did not pass web::ntp.
struct no_ntp_part {
  template <class Options>
  no_ntp_part(uring::ring& /*ring*/, exec::executor& /*ex*/, const Options& /*options*/) noexcept {}
  web_host::no_clock* clock() noexcept { return nullptr; }
  void start(exec::executor& /*ex*/, io::cancel_token /*stop*/) noexcept {}
  template <class Reports>
  void report_to(const Reports& /*reports*/) noexcept {}
};
// The NTP part for host clock `Clock` (web_host::clock_for) reporting to `Reports`, over
// dual-stack sockets with web::ipv6 (`V6`), keeping the clock's stability with
// web::stability (`Stable`): <vtr/web_host/host_ntp.hpp> gives web::wall_clock's.
template <class Clock, class Reports, bool V6, bool Stable>
struct ntp_part_for {
  using type = no_ntp_part;
};
// Whether `Options` (std::tuple<const Options&...>, split_options's) has web::stability.
template <class Options>
inline constexpr bool stable_in = false;
template <class... Options>
inline constexpr bool stable_in<std::tuple<const Options&...>> =
    web_host::has_option<stability, Options...>;
// Whether `Options` (as stable_in's) has web::metrics.
template <class Options>
inline constexpr bool metered_in = false;
template <class... Options>
inline constexpr bool metered_in<std::tuple<const Options&...>> =
    web_host::has_option<metrics, Options...>;
// The lines web::live_log's feed keeps (its option's), or 0 without it.
template <class... Options>
std::uint32_t live_records(const std::tuple<const Options&...>& options) noexcept {
  if constexpr (web_host::has_option<live_log, Options...>)
    return std::get<const live_log&>(options).records;
  else {
    (void)options;
    return 0;
  }
}

// No metrics: the application did not pass web::metrics.
struct no_metrics {};
// With web::metrics: what the host view's metrics hook reads, built by run_with once the
// application is (every pointer outlives it): the executor's clock and the start, the server's
// counters (`Server`: plain_server, or the HTTPS server, whose handshakes count too, and with
// web::h3 HTTP/3's service's once open built it), the router's (`App`), the requests by version and
// status (`Counter`, a web_host::request_counter) and, with web::mdns, the responder's (`Names`,
// the mDNS part; no_mdns_part has no counters), and the memory gauges: the pools run_with listed
// (`Registry`, web_host::pool_registry) and the request arenas' memory. The kernel's TCP/IP
// counters are not read: no ip or tcp; nor is a DHCP client's, as the host runs none.
template <class Server, class App, class Counter, class Names, class Registry>
struct metrics_source {
  const exec::executor* ex;
  time::instant started;
  const Server* server;
  App* app;
  const Counter* requests;
  const Names* names;
  const Registry* pools;
  const alloc::arena_memory* arenas;

  static void metrics_of(const void* ctx, web::server_metrics& out) noexcept {
    const auto* self = static_cast<const metrics_source*>(ctx);
    web_host::fill_http(out, self->ex->now() - self->started, self->server->server_stats(),
                        self->app->stats());
    if constexpr (requires { self->server->h2_stats(); })
      web_host::fill_requests(out, self->requests->counts(), self->server->server_stats(),
                              &self->server->h2_stats());
    else
      web_host::fill_requests(out, self->requests->counts(), self->server->server_stats());
    if constexpr (requires { self->server->tls_stats(); })
      web_host::fill_tls(out, self->server->tls_stats());
    if constexpr (requires { self->server->h3_service(); })
      if (const auto* h3 = self->server->h3_service())
        web_host::fill_h3(out, *h3);
    if constexpr (requires { self->names->stats(); })
      web_host::fill_mdns(out, self->names->stats());
    self->pools->fill_memory(out, *self->arenas);
  }
};

// With web::metrics: the host's pools into `registry` (web_host::pool_registry): the
// connections' and the responses', then each part's (its list_pools; the fetcher's parts
// hold their pools as members).
template <class Registry, class... Parts>
void list_pools(Registry& registry, const Parts&... parts) noexcept {
  registry.add("conn", conn_pool);
  registry.add("resp", resp_pool);
  const auto each = [&registry](const auto& part) {
    if constexpr (requires { part.list_pools(registry); })
      part.list_pools(registry);
    else if constexpr (requires {
                         part.resolver_pool;
                         part.client_pool;
                       }) {
      registry.add("fetch dns", part.resolver_pool);
      registry.add("fetch", part.client_pool);
    }
  };
  (each(parts), ...);
}

// No mDNS part: the application did not pass web::mdns.
struct no_mdns_part {
  template <class Options>
  explicit no_mdns_part(const Options& /*options*/) noexcept {}
  bool open(uring::ring& /*ring*/, exec::executor& /*ex*/, std::uint16_t /*http_port*/,
            std::uint16_t /*https_port*/) noexcept {
    return true;
  }
  void start(exec::executor& /*ex*/, io::cancel_token /*stop*/) noexcept {}
  template <class Reports>
  void report_to(const Reports& /*reports*/) noexcept {}
};
// The mDNS part when the set has web::mdns (`Mdns`), reporting to `Reports`, dual-stack with
// web::ipv6 (`V6`), telling the server the name it answers for when the server makes its own
// certificate (`Named`): <vtr/web_host/host_mdns.hpp> gives it.
template <bool Mdns, class Reports, bool V6, bool Named>
struct mdns_part_for {
  using type = no_mdns_part;
};

// No test services: the application did not pass web::test_services.
struct no_services_part {
  template <class Options>
  explicit no_services_part(const Options& /*options*/) noexcept {}
  bool open(uring::ring& /*ring*/) noexcept { return true; }
  void start(exec::executor& /*ex*/, io::cancel_token /*stop*/) noexcept {}
};
// The test services' part when the set has web::test_services (`Services`), listening
// dual-stack with web::ipv6 (`V6`): <vtr/web_host/host_test_services.hpp> gives it.
template <bool Services, bool V6>
struct services_part_for {
  using type = no_services_part;
};

// The application over `State...` with host clock `Clock`: with web::ntp the NTP clock is
// the Date source; without it, the realtime clock, bound after the state. `View` is the
// host view (web_host::view_for).
template <class Api, class Clock, class View, class... State>
using application_for =
    std::conditional_t<std::is_same_v<Clock, web_host::no_clock>,
                       web_host::application<Api, fetcher, Clock, View, State..., realtime_clock>,
                       web_host::application<Api, fetcher, Clock, View, State...>>;
// The host view of `Options` (std::tuple<const Options&...>, split_options's).
template <class Options>
struct view_in;
// The view of a tuple of options.
template <class... Options>
struct view_in<std::tuple<const Options&...>> {
  using type = web_host::view_for<Options...>;
};

// The event log on stderr, for web::event_log, and with web::live_log (`Live`) its feed
// (<vtr/web_host/host_log.hpp>).
template <class Option, bool Live>
class log_part;
// No event log: nothing logged, nothing linked.
struct no_log_part {
  using events_type = void;
  no_log_part(time::clock_ref /*clock*/, exec::executor& /*ex*/,
              std::uint32_t /*records*/) noexcept {}
  void start(exec::executor& /*ex*/, io::cancel_token /*stop*/) noexcept {}
  void flush() noexcept {}
  [[nodiscard]] const void* events() const noexcept { return nullptr; }
};
// The log part for an event-log option (void: none), with the live log's feed when `Live`.
template <class Option, bool Live>
struct log_part_for {
  using type = log_part<Option, Live>;
};
// No event-log option: no part.
template <bool Live>
struct log_part_for<void, Live> {
  static_assert(!Live, "web::live_log needs web::event_log");
  using type = no_log_part;
};
// Whether `Options` (as stable_in's) has web::live_log.
template <class Options>
inline constexpr bool live_in = false;
template <class... Options>
inline constexpr bool live_in<std::tuple<const Options&...>> =
    web_host::has_option<live_log, Options...>;
// Whether `Options` (as stable_in's) has web::connection_limit.
template <class Options>
inline constexpr bool limited_in = false;
template <class... Options>
inline constexpr bool limited_in<std::tuple<const Options&...>> =
    web_host::has_option<connection_limit, Options...>;

// What every run shares: the ring, the executor, the HTTP listener on settings.port (dual-stack
// with web::ipv6: `V6`), the fetcher's parts when the table takes one, the NTP part with web::ntp
// among `options`, the event log when `LogOption` is one (void: none; every request then through
// web_host::logged_handler), and the application over `state` and the host clock (`Clock`: the NTP
// clock, else the realtime one); `server` opens what else it serves, then the test services' part
// with web::test_services (`Services`) and the mDNS part with web::mdns (`Mdns`) open theirs (any
// false: run returns 1); then the server serves until a signal. Both servers answer through that
// one application's router. After the stop, what the log holds is written out.
template <class Api, class Clock, class LogOption, bool V6, bool Mdns, bool Services, class Server,
          class Options, class... State>
int run_with(Server& server, const Options& options, State&&... state) {
  using application_type =
      application_for<Api, Clock, typename view_in<Options>::type, std::decay_t<State>...>;
  static_assert(
      requires(const typename application_type::router_type& r) { r.unix_time(); },
      "the router has the host's wall clock, so responses carry Date");
  using parts_type = std::conditional_t<application_type::fetches, fetch_parts, no_fetch_parts>;
  using log_type = typename log_part_for<LogOption, live_in<Options>>::type;
  using reports_type = web_host::reports_for<typename log_type::events_type>;
  using ntp_type = typename ntp_part_for<Clock, reports_type, V6, stable_in<Options>>::type;
  static_assert(!stable_in<Options> || !std::is_same_v<ntp_type, no_ntp_part>,
                "web::stability needs web::ntp in the same set");
  // A server that makes its own certificate names the label mDNS answers for (`named`).
  constexpr bool named = Mdns && requires { requires Server::self_signed; };
  using mdns_type = typename mdns_part_for<Mdns, reports_type, V6, named>::type;
  using services_type = typename services_part_for<Services, V6>::type;
  using counter_type =
      web_host::request_counter_for<metered_in<Options>, typename log_type::events_type>;
  using served_type = web_host::served_handler<
      typename application_type::router_type,
      web_host::served_events_for<metered_in<Options>, typename log_type::events_type>>;
  const unsigned limit = served_connections(options);
  // The completion queue for a connection limit: a receive and a send each at most, and the
  // listeners' and services' few (init clamps it to the kernel's largest). Without one it has
  // the usual size, and the kernel keeps what does not fit (uring::ring::init).
  unsigned operations = uring::ring::default_operations;
  if constexpr (limited_in<Options>) {
    reserve_descriptors(limit);
    operations = (limit < uring::ring::max_completions ? 2 * limit : limit) + 64;
  }
  install_signals();
  uring::ring ring;
  if (!ring.init(256, operations)) {
    std::fprintf(stderr, "io_uring is not available\n");
    return 1;
  }
  // The server outlives this function, but what its open takes from the ring (the HTTPS
  // listener) must end before the ring: closed on every return from here.
  struct server_closer {
    Server& server;
    explicit server_closer(Server& closed) noexcept : server(closed) {}
    server_closer(const server_closer&) = delete;
    server_closer& operator=(const server_closer&) = delete;
    ~server_closer() { server.close(); }
  } closing{server};
  uring::monotonic_clock clock;
  web_host::arena_pages pages(settings.arena_page_bytes); // outlives every connection
  exec::executor ex{time::clock_ref(clock)};
  log_type log(time::clock_ref(clock), ex, live_records(options));
  if constexpr (!std::is_void_v<LogOption>) // the run-time levels' start (event_log_at::with)
    log.events()->start_levels(std::get<const LogOption&>(options));
  auto listener = listen_on<V6>(ring, settings.port, limit);
  if (!listener) {
    std::fprintf(stderr, "cannot listen on port %u\n", unsigned{settings.port});
    return 1;
  }
  if (!server.open(ring))
    return 1;
  services_type services(options);
  if (!services.open(ring))
    return 1;
  mdns_type names(options);
  std::uint16_t https_port = 0;
  if constexpr (requires { server.https_port(); })
    https_port = server.https_port();
  if (!names.open(ring, ex, listener->local_endpoint().port(), https_port))
    return 1;
  if constexpr (named)
    names.watch_names(&Server::named, &server);
  parts_type parts(ring, ex, V6);
  typename application_type::fetcher_type* fetch = nullptr;
  if constexpr (application_type::fetches)
    fetch = &parts.fetch;
  ntp_type time(ring, ex, options);
  if constexpr (web_host::reports_anything<reports_type>) {
    const reports_type reports{log.events()};
    server.report_to(reports);
    time.report_to(reports);
    names.report_to(reports);
    if constexpr (application_type::fetches) {
      parts.lookups.report_to(web_host::dns_hook::to(*log.events()));
      parts.fetch.report_to(web_host::fetch_hook_to<web::fetch_hook>(*log.events()));
    }
  }
  // Built in place (a prvalue): the application is neither copied nor moved.
  auto app = [&] {
    if constexpr (application_type::clocked)
      return application_type(fetch, time.clock(), std::forward<State>(state)...);
    else
      return application_type(fetch, time.clock(), std::forward<State>(state)..., realtime_clock{});
  }();
  if constexpr (stable_in<Options>)
    time.show_stability(app.view()); // the NTP service's record, to the application's view
  // With web::metrics, the requests by version and status; else empty.
  counter_type counter(log.events());
  using registry_type =
      std::conditional_t<metered_in<Options>, web_host::pool_registry, no_metrics>;
  using metrics_type = std::conditional_t<
      metered_in<Options>,
      metrics_source<Server, application_type, counter_type, mdns_type, registry_type>, no_metrics>;
  [[maybe_unused]] registry_type pools;
  [[maybe_unused]] metrics_type metered{};
  if constexpr (metered_in<Options>) { // the counters and the pools, to the view, from now
    list_pools(pools, parts, time, names);
    metered = {&ex, ex.now(), &server, &app, &counter, &names, &pools, &pages.memory()};
    app.view().show_metrics(&metrics_type::metrics_of, &metered);
  }
  if constexpr (live_in<Options>)
    app.view().show_live_log(log.feed()); // the event log's feed, to the view
  if constexpr (requires { server.connect(app); })
    server.connect(app); // the application's web::tls_identity, if it passed one
  served_type served(app.handler(), web_host::served_events(counter, log.events()), app.causes());
  print_serving<V6>("http", listener->local_endpoint().port());
  server.announce();
  std::fflush(stdout);
  io::cancel_source stop;
  log.start(ex, stop.token());
  time.start(ex, stop.token());
  services.start(ex, stop.token());
  names.start(ex, stop.token());
  // The connections end on the stop. Who pressed Ctrl-C waits this long at most for clients that
  // take no answer, in every version of HTTP.
  io::cancel_source cut;
  const linux_host::after_stop last_answers(ex, stop.token(), cut, time::seconds(5));
  exec::run(ex, server.serve(ring, ex, *listener, served.get(), pages.memory(), stop, cut.token()),
            ring);
  stop.request_cancel();
  exec::drain(ex, ring); // the ring must not resume a connection after the executor is gone
  log.flush();
  return 0;
}

// The server for the host options: plain_server unless they ask for HTTPS (`Https`, the
// web::https option's type, void without one), whose server <vtr/web_host/host_https.hpp>
// gives, with HTTP/2 when they ask for it too (`H2`) and HTTP/3 (`H3`), reporting its
// handshakes to `Reports`, its listener dual-stack with web::ipv6 (`V6`). The event log and
// NTP are the run's, not a server's.
template <class Https, bool H2, class Reports, bool V6, bool H3>
struct server_for;
// Plain HTTP (web::h2 or web::h3 without web::https is refused by run).
template <bool H2, class Reports, bool V6, bool H3>
struct server_for<void, H2, Reports, V6, H3> {
  using type = plain_server;
};

// The reports of a run with the host options `Options...` (reports.hpp: its event log's
// events, or none).
template <class... Options>
using reports_of = web_host::reports_for<
    typename log_part_for<web_host::event_log_of<Options...>,
                          web_host::has_option<live_log, Options...>>::type::events_type>;

} // namespace linux_host

// Serves `Api` over the state among `args`, with the host options among them, until a
// signal (see the header comment).
template <class Api, class... Args>
int run(Args&&... args) {
  return web_host::split_options(
      []<class... Options, class... State>(std::tuple<const Options&...> options,
                                           State&&... state) {
        static_assert(
            ((web_host::https_option<Options> || std::is_same_v<Options, h2> ||
              std::is_same_v<Options, h3> || std::is_same_v<Options, ntp> ||
              std::is_same_v<Options, mdns> || std::is_same_v<Options, ipv6> ||
              std::is_same_v<Options, link_local> || std::is_same_v<Options, zoned_display> ||
              std::is_same_v<Options, test_services> || std::is_same_v<Options, connection_limit> ||
              std::is_same_v<Options, stability> || std::is_same_v<Options, metrics> ||
              std::is_same_v<Options, live_log> || web_host::event_log_option<Options>) &&
             ...),
            "web::run on Linux: of the host options, web::https, web::h2, web::h3, web::ntp, "
            "web::stability, web::metrics, web::mdns, web::ipv6, web::test_services, "
            "web::connection_limit, web::event_log and web::live_log are served here, "
            "web::link_local "
            "and web::zoned_display accepted");
        using https_type = web_host::https_of<Options...>;
        constexpr bool h2_too = web_host::has_option<h2, Options...>;
        constexpr bool v6 = web_host::has_option<ipv6, Options...>;
        constexpr bool h3_too = web_host::has_option<h3, Options...>;
        static_assert(!std::is_void_v<https_type> || !h2_too,
                      "web::h2 needs web::https in the same set");
        static_assert(!std::is_void_v<https_type> || !h3_too,
                      "web::h3 needs web::https in the same set");
        typename linux_host::server_for<https_type, h2_too, linux_host::reports_of<Options...>, v6,
                                        h3_too>::type server(options);
        return linux_host::run_with<Api, web_host::clock_for<Options...>,
                                    web_host::event_log_of<Options...>, v6,
                                    web_host::has_option<mdns, Options...>,
                                    web_host::has_option<test_services, Options...>>(
            server, options, std::forward<State>(state)...);
      },
      std::forward<Args>(args)...);
}

} // namespace vtr::web

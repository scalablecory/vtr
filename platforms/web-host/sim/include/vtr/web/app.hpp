// The simulated web host: `web::run<Api>(state...)` for a twin test, the application file
// built unchanged against the native stack of a simulated host
// (vtr/net/testing/sim_network.hpp). The test fills a sim_host::environment (the stack,
// the executor, the resolver's server and seed, the stop), points sim_host::current at it
// and calls vtr::platform::app_main(). There `run` builds the application and its server
// on the environment, spawns the accept loop on the executor and returns 0 at once; the
// test then drives the network and reads the counters the environment exposes. The
// environment owns what `run` built (the application, its pools and the fetcher's) and
// destroys it: the test runs the stop to its end, and destroys the environment after the
// simulated stacks, which may hold the pools' buffers until they are gone. Hosted only (the
// application is on the heap): a test's composition, not an image's.
//
// Host options (decision 0104, <vtr/web_host/options.hpp>) may be passed among the state,
// in any order: web::https (<vtr/web/https.hpp>; its server's DRBG seeded from the
// environment's seed, so a twin's handshakes are the same in every run), web::mdns
// (<vtr/web/mdns.hpp>; the responder keyed from that seed, the address the stack's when
// `run` is called), web::test_services (<vtr/web/test_services.hpp>), web::ntp
// (<vtr/web/ntp.hpp>; the service's resolver at dns_server, keyed from the seed; its clock
// the router's Date source, environment::clock), web::event_log
// (<vtr/web/log.hpp>; the host's events in a recording sink, environment::log, drained by
// a task on the executor; every request through web_host::logged_handler) and
// web::connection_limit (<vtr/web_host/options.hpp>; environment::connections, when set,
// replaces it as the Linux host's flags replace options). Each is a part,
// `option_part<Option, Context>`, that the option's header defines
// (<vtr/web_host/host_*.hpp>); a part may have `run(stop)`, spawned beside the server, and
// the HTTPS part serves the table on both ports in place of http::serve.
#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/log/record.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/memory.hpp>
#include <vtr/web/errors.hpp>
#include <vtr/web_host/application.hpp>
#include <vtr/web_host/arena_pages.hpp>
#include <vtr/web_host/delivery.hpp>
#include <vtr/web_host/hosted_symbols.hpp>
#include <vtr/web_host/ipv6_option.hpp>
#include <vtr/web_host/listed_resolver.hpp>
#include <vtr/web_host/metrics_fill.hpp>
#include <vtr/web_host/options.hpp>
#include <vtr/web_host/reported_resolver.hpp>
#include <vtr/web_host/request_counts.hpp>
#include <vtr/web_host/request_log.hpp>

namespace vtr::platform {
// The application file's entry, which calls web::run (the image platforms declare it in
// vtr/platform/platform.hpp).
int app_main() noexcept;
} // namespace vtr::platform

namespace vtr::http2 {
struct server_stats; // <vtr/http2/server.hpp>, with web::h2
} // namespace vtr::http2

namespace vtr::http3 {
struct server_stats; // <vtr/http3/server.hpp>, with web::h3
} // namespace vtr::http3

namespace vtr::web_host {
struct https_stats;       // <vtr/web_host/https.hpp>
struct connection_budget; // likewise
class self_signed;        // <vtr/web_host/self_signed.hpp>
struct ntp_events;        // <vtr/web_host/ntp_service.hpp>
struct ipv6_view;         // <vtr/web_host/ipv6_option.hpp>
class native_link_local;  // <vtr/web_host/native_link_local.hpp>
} // namespace vtr::web_host

namespace vtr::dhcp6 {
struct client_stats; // <vtr/dhcp6/dhcp6.hpp>
} // namespace vtr::dhcp6

namespace vtr::mdns {
struct responder_stats; // <vtr/mdns/responder.hpp>
} // namespace vtr::mdns

namespace vtr::log {
template <std::size_t N>
class recording_sink; // <vtr/log/recording.hpp>
} // namespace vtr::log

namespace vtr::web {

struct h2;         // <vtr/web/h2.hpp>
struct h3;         // <vtr/web/h3.hpp>
struct ipv6;       // <vtr/web/ipv6.hpp>
struct link_local; // <vtr/web/link_local.hpp>
struct mdns;       // <vtr/web/mdns.hpp>

namespace sim_host {
using resolver_type = dns::resolver<net::legacy::udp_socket_source, exec::executor, 4>;
// The fetcher's resolver: its answers reported through a hook (reports.hpp), since
// web::fetcher's type cannot depend on the options.
using fetch_resolver_type = web_host::reported_resolver<resolver_type, web_host::dns_hook>;
using connector_type =
    dns::connector<fetch_resolver_type, net::legacy::tcp_stream_source, exec::executor>;
// Records the event log's recording sink keeps (web::event_log; env.log).
inline constexpr std::size_t log_records = 256;
} // namespace sim_host

namespace sim_host {
// With web::ipv6, the fetcher's resolver: over dual-stack sockets, asking the environment's
// DNS server (mapped) and DHCPv6's at each lookup (web_host::listed_resolver), AAAA as well
// as A, its answers reported through the same hook.
using resolver6_type = dns::resolver<net::legacy::udp6_socket_source, exec::executor, 4>;
using fetch6_resolver_type = web_host::listed_resolver<resolver6_type, web_host::dns_hook>;
using connector6_type =
    dns::connector<fetch6_resolver_type, net::legacy::tcp6_stream_source, exec::executor>;
} // namespace sim_host

// What an application's handler names to fetch from another web server (fetch.hpp): without
// web::ipv6 `fetcher`, over IPv4; with it `fetcher6`, which asks AAAA and A and connects
// over either family (web_host::fetcher_of_set refuses the other pairings). Both carry the
// event log's hook (fetch.hpp), whether or not the set has the event log: a handler names
// the type before the options are seen.
using fetcher = basic_fetcher<sim_host::connector_type, exec::executor, fetch_hook>;
using fetcher6 = basic_fetcher<sim_host::connector6_type, exec::executor, fetch_hook>;
// The error page an application opts into by passing one among its state (errors.hpp,
// decision 0105): its trace named by the test process's exported symbols.
using error_page = basic_error_page<web_host::hosted_symbols>;
// The same page for a program that is to hold none of its source's text (errors.hpp).
using error_page_without_source = basic_error_page_without_source<web_host::hosted_symbols>;

namespace sim_host {

// What a twin test gives `run`, and what `run` gives back. Neither copied nor moved.
struct environment {
  net::stack* stack = nullptr; // the simulated host's; outlives the environment
  // What the host's receive loop calls after each frame (the network's input_hook, a twin's
  // basic_sim_network<P, web_host::input_tap>), which the event log listens to for the
  // acknowledgments (delivery.hpp); null: none, and no acknowledgment is shown.
  web_host::input_tap* input = nullptr;
  exec::executor* ex = nullptr;  // the network's; likewise
  io::ipv4_address dns_server{}; // the resolver's server; unspecified: none
  random::key seed;              // the resolver's, the TLS DRBG's, mDNS's
  std::uint16_t port = 80;       // the HTTP listener's
  io::cancel_token stop;         // ends the server and every request
  // The request arenas' page size (web_host::arena_pages), the Linux host's --arena-page.
  std::uint32_t arena_page_bytes = web_host::default_arena_page_bytes;
  // The connection limit the twin passes in place of the application's (web::connection_limit,
  // or web_host::default_connection_limit without one); 0: the application's.
  unsigned connections = 0;
  // Set by run: the request arenas' memory, its counters (pages and runs taken, refusals)
  // and its spare; a test may swap its heap hooks (a page source that refuses).
  alloc::arena_memory* arenas = nullptr;
  // Called by run once `arenas` is set, before anything serves (null: nothing): a test may
  // swap the heap hooks for what the parts take as they start (HTTP/3's slots).
  void (*on_arenas)(alloc::arena_memory&) = nullptr;
  // The pages the server's connection pool and its response pool grow by (paged, as an
  // image's are: decision 0113 item 7): refusing nothing until a test limits them
  // (page_limit, fail_after), as a page heap that runs out. They outlive what run built:
  // the environment's destructor destroys that first.
  sim::faulty_allocator<> conn_pages{0x636f6e6e};
  sim::faulty_allocator<> resp_pages{0x72657370};
  // The simulated firmware's real-time clock, as the UEFI hosts read theirs: what the NTP
  // part's clock is seeded from when it starts (UTC seconds since 1970, or why it gives
  // nothing). Empty: no RTC, an unseeded clock and nothing logged (the Linux host's case).
  std::optional<std::expected<std::int64_t, std::string_view>> rtc;
  const http::server_stats* server = nullptr; // set by run
  const router_stats* router = nullptr;       // set by run
  const fetch_stats* fetches = nullptr;       // set by run when the table takes a fetcher
  // Set by run when the application asks for HTTPS: the TLS server's counters and budget.
  const web_host::https_stats* https = nullptr;
  const web_host::connection_budget* https_budget = nullptr;
  // Set by run when the application asks for web::h2: HTTP/2's counters (buffers_peak: the
  // most connection buffers one HTTP/2 connection held at once).
  const http2::server_stats* h2 = nullptr;
  // Set by run when the application asks for web::h3: HTTP/3's counters (its service on
  // UDP at the HTTPS port).
  const http3::server_stats* h3 = nullptr;
  // Set by run when the application asks for HTTPS without credentials: the self-signed
  // identity the host made (its certificate, fingerprint and pin).
  const web_host::self_signed* identity = nullptr;
  // Set by run when the application asks for mDNS: the responder's counters.
  const vtr::mdns::responder_stats* mdns = nullptr;
  // Set by run when the application asks for IPv6 (`stack` must then have IPv6): the
  // addresses and DHCPv6 DNS servers the host's watch last read, and DHCPv6's counters.
  const web_host::ipv6_view* ipv6 = nullptr;
  const dhcp6::client_stats* dhcp6 = nullptr;
  // Set by run when the application asks for web::link_local: its part (the phase, the
  // address it holds, its engine's counters). Its address changes reach the other parts as
  // address_changed does.
  const web_host::native_link_local* link_local = nullptr;
  // Set by run when the application asks for NTP: the disciplined clock (its status page's
  // values) and the service's counters.
  const wall_clock* clock = nullptr;
  const web_host::ntp_events* ntp = nullptr;
  // Set by run when the application asks for the event log: what the host logged, drained
  // by its task on `ex` (the last log_records records).
  const vtr::log::recording_sink<log_records>* log = nullptr;
  // Likewise: the most records that waited in the event log's ring (sim_host's
  // peak_recording), and the records its full ring refused, `log_dropped(log_part)`.
  const std::size_t* log_peak = nullptr;
  std::uint64_t (*log_dropped)(void* part) noexcept = nullptr;
  void* log_part = nullptr;
  // Set by run when the application asks for the live log too (web::live_log): its feed.
  const web::log_feed* live_log = nullptr;
  // Likewise: the status line a display would show now (web_host::format_status), written
  // into `out`, through `status_line(status_part, out)`.
  std::string_view (*status_line)(const void* part, std::span<char> out) noexcept = nullptr;
  const void* status_part = nullptr;
  // Set by run when the event log has run-time levels (web::event_log_levels): sets a
  // category's level while the host runs, through `set_level(level_part, category, at)`
  // (log::logger::set_level: false for a category past its slots).
  bool (*set_level)(void* part, const vtr::log::category& category,
                    vtr::log::level at) noexcept = nullptr;
  void* level_part = nullptr;

  explicit environment(random::key resolver_seed) noexcept : seed(resolver_seed) {}
  environment(const environment&) = delete;
  environment& operator=(const environment&) = delete;
  ~environment() {
    if (destroy_ != nullptr)
      destroy_(app_);
  }
  // For run only: takes what it built, destroyed with the environment, and what tells its
  // parts of an address change.
  void own(void* app, void (*destroy)(void*), void (*changed)(void*) noexcept) noexcept {
    VTR_ASSERT(app_ == nullptr);
    app_ = app;
    destroy_ = destroy;
    changed_ = changed;
  }
  // The simulated lease: the test changes the stack's IPv4 address and `dns_server` (bound,
  // or given up: both unspecified), then calls this, as the UEFI host's DHCP calls its
  // services' address_changed. The parts that watch (the NTP part, mDNS, the fetcher's
  // resolver) read them again. Nothing before run.
  void address_changed() noexcept {
    if (changed_ != nullptr)
      changed_(app_);
  }

private:
  void* app_ = nullptr;
  void (*destroy_)(void*) = nullptr;
  void (*changed_)(void*) noexcept = nullptr;
};

// The environment app_main's run uses: set by the test before it calls app_main.
inline environment* current = nullptr;

// The fetcher and what it stands on: the resolver over the host's UDP, the connector over
// its TCP, the client's own pool.
struct fetch_parts {
  explicit fetch_parts(environment& env)
      : sockets(net::udp_socket_source{env.stack}), streams(net::tcp_stream_source{env.stack}),
        resolver(sockets, *env.ex, resolver_pool, dns::config{.seed = env.seed}),
        reported(resolver), connector(reported, streams, *env.ex),
        fetch(connector, *env.ex, client_pool) {
    follow(env);
  }
  // The resolver at `env`'s DNS server now (none when it is unspecified).
  void follow(const environment& env) noexcept {
    const io::ipv4_endpoint server{env.dns_server, dns::server_port};
    resolver.set_servers(std::span(&server, env.dns_server != io::ipv4_address{} ? 1 : 0));
  }
  fixed_buffer_pool<2048, 8> resolver_pool;
  fixed_buffer_pool<8192, 16> client_pool; // two per get: request and response
  net::legacy::udp_socket_source sockets;
  net::legacy::tcp_stream_source streams;
  resolver_type resolver;
  fetch_resolver_type reported; // the event log's DNS hook, set by the bundle
  connector_type connector;
  fetcher fetch;
};
// With web::ipv6, the fetcher6 and what it stands on: the resolver over the host's
// dual-stack UDP, asking the servers `servers` lists at each lookup, the connector over its
// dual-stack TCP, the client's own pool.
struct fetch6_parts {
  explicit fetch6_parts(environment& env)
      : home(&env), sockets(net::udp6_socket_source{env.stack}),
        streams(net::tcp6_stream_source{env.stack}),
        resolver(sockets, *env.ex, resolver_pool, dns::config{.seed = env.seed}),
        reported(resolver, &servers<web_host::ipv6_view>, this),
        connector(reported, streams, *env.ex), fetch(connector, *env.ex, client_pool) {}
  // The listed resolver reads the servers at each lookup: nothing to follow.
  void follow(const environment& /*env*/) noexcept {}
  // The IPv6 part's view, whose DHCPv6 DNS servers `servers` lists (set by the bundle).
  void use_ipv6(const web_host::ipv6_view& from) noexcept { view = &from; }
  // The DNS servers now (web_host::server_list_fn): the environment's, mapped, then
  // DHCPv6's. A template so that `View` (web_host::ipv6_view, declared here, defined by
  // <vtr/web_host/ipv6_option.hpp>, which web::ipv6's part includes) is complete where it
  // is instantiated.
  template <class View>
  static std::size_t
  servers(const void* self,
          std::span<io::ipv6_address, web_host::max_listed_servers> out) noexcept {
    const auto* built = static_cast<const fetch6_parts*>(self);
    std::size_t count = 0;
    if (built->home->dns_server != io::ipv4_address{})
      out[count++] = io::ipv6_address::mapped(built->home->dns_server);
    if (const View* from = built->view; from != nullptr)
      for (const auto& server : from->dns_servers())
        if (count < out.size())
          out[count++] = server;
    return count;
  }

  environment* home; // the one run built this on
  const web_host::ipv6_view* view = nullptr;
  fixed_buffer_pool<2048, 8> resolver_pool;
  fixed_buffer_pool<8192, 16> client_pool; // two per get: request and response
  net::legacy::udp6_socket_source sockets;
  net::legacy::tcp6_stream_source streams;
  resolver6_type resolver;
  fetch6_resolver_type reported; // the event log's DNS hook, set by the bundle
  connector6_type connector;
  fetcher6 fetch;
};
// No fetcher: the table takes none.
struct no_fetch_parts {
  explicit no_fetch_parts(environment&) noexcept {}
};

// What each option's part is built from: the environment, the connection pools, and every
// option of the set (a part may read another's).
template <class... Options>
struct part_context {
  // Whether the set has option `O`.
  template <class O>
  static constexpr bool has = web_host::has_option<O, Options...>;
  // The set's web::https (its type says whether credentials were given), or void.
  using https_type = web_host::https_of<Options...>;
  static constexpr bool secure = !std::is_void_v<https_type>;
  // web::ipv6: every listener is the stack's dual-stack one (both families on its port).
  static constexpr bool dual = has<ipv6>;
  using listener_type =
      std::conditional_t<dual, net::legacy::tcp6_listener, net::legacy::tcp_listener>;
  using log_option = web_host::event_log_of<Options...>; // void: no event log

  // Listens on `port` in the set's families.
  static io::result<listener_type> listen(net::stack& st, std::uint16_t port) {
    if constexpr (dual)
      return net::legacy::tcp6_listen(st, port);
    else
      return net::legacy::tcp_listen(st, port);
  }

  environment& env;
  buffer_pool& conn_pool;
  std::tuple<const Options&...> options; // run's arguments, read while the parts are built
  unsigned connections;                  // the connection limit, served over every port

  // The set's option `O`.
  template <class O>
  [[nodiscard]] const O& option() const noexcept {
    return std::get<const O&>(options);
  }
};

// The part `Option` adds to the set over `Context` (a part_context): defined by the
// option's header (the header comment).
template <class Option, class Context>
class option_part;

// web::connection_limit's part: nothing of its own; the bundle serves the limit
// (part_context::connections).
template <class Context>
class option_part<connection_limit, Context> {
public:
  explicit option_part(const Context&) noexcept {}
};

// What `run` builds and the environment owns: the pools, the fetcher's parts, each option's
// part, and the application.
template <class Api, class Options, class... State>
struct bundle;

// The server's pools' page sources (environment::conn_pages, resp_pages), and their buffers: a
// connection's (its read buffer, as the UEFI host's conn_buffer_bytes) and a response's.
using server_page_ref = alloc::allocator_ref<sim::faulty_allocator<>>;
inline constexpr std::uint32_t conn_buffer_bytes = 16384;
inline constexpr std::uint32_t resp_buffer_bytes = 4096;

// The events type of the event-log part for `Option` over `Context` (void: no event log).
template <class Option, class Context>
struct events_of {
  using type = typename option_part<Option, Context>::events_type;
};
// No event log: no events.
template <class Context>
struct events_of<void, Context> {
  using type = void;
};
// What a part over `Context` reports to (web_host::reports_for its event log's events).
template <class Context>
using reports_of =
    web_host::reports_for<typename events_of<typename Context::log_option, Context>::type>;

// Points `part` at `reports`, when it reports.
template <class Part, class Reports>
void report_to(Part& part, const Reports& reports) noexcept {
  if constexpr (requires { part.report_to(reports); })
    part.report_to(reports);
}

// The bundle with its options as a std::tuple of their types.
template <class Api, class... Options, class... State>
struct bundle<Api, std::tuple<Options...>, State...> {
  using clock_type = web_host::clock_for<Options...>;
  using context_type = part_context<Options...>;
  // fetcher6 with web::ipv6, fetcher without (fetcher_of_set refuses the other pairings).
  using fetcher_type = typename web_host::fetcher_of_set<Api, fetcher, fetcher6,
                                                         context_type::template has<ipv6>>::type;
  using application_type = web_host::application<Api, fetcher_type, clock_type,
                                                 web_host::view_for<Options...>, State...>;
  using parts_type = std::conditional_t<
      !application_type::fetches, no_fetch_parts,
      std::conditional_t<std::is_same_v<fetcher_type, fetcher6>, fetch6_parts, fetch_parts>>;
  using log_option = web_host::event_log_of<Options...>;
  using events_type = typename events_of<log_option, context_type>::type;
  static constexpr bool secure = context_type::secure;
  static constexpr bool metered = context_type::template has<web::metrics>;
  using counter_type = web_host::request_counter_for<metered, events_type>;
  using served_type = web_host::served_handler<typename application_type::router_type,
                                               web_host::served_events_for<metered, events_type>>;

  template <class... Args>
  bundle(environment& env, std::tuple<const Options&...> options, Args&&... args)
      : home(&env), connections(env.connections != 0 ? env.connections
                                                     : web_host::connection_limit_of(options)),
        conn_pool(conn_buffer_bytes, server_page_ref(env.conn_pages)),
        resp_pool(resp_buffer_bytes, server_page_ref(env.resp_pages)), pages(env.arena_page_bytes),
        parts(env), options_parts(context_of<Options>(env, options)...),
        app(pointer(parts), clock(), std::forward<Args>(args)...), counter(events()),
        served(app.handler(), web_host::served_events(counter, events()), app.causes()) {
    (void)options;                                            // unused when there is no option
    if constexpr (context_type::template has<web::stability>) // the record, to the view
      part<web::ntp>().service().show_stability(app.view());
    if constexpr (metered) { // the counters and the pools, to the view, timed from now
      started = env.ex->now();
      list_pools();
      app.view().show_metrics(&metrics_of, this);
    }
    if constexpr (context_type::template has<web::live_log>) { // the event log's feed, to the view
      static_assert(!std::is_void_v<log_option>, "web::live_log needs web::event_log");
      app.view().show_live_log(part<log_option>().feed());
    }
    if constexpr (!std::is_void_v<log_option>) {
      const web_host::reports_for<events_type> reports{events()};
      std::apply([&](auto&... part) { (report_to(part, reports), ...); }, options_parts);
      if constexpr (application_type::fetches) {
        parts.reported.report_to(web_host::dns_hook::to(*events()));
        parts.fetch.report_to(web_host::fetch_hook_to<web::fetch_hook>(*events()));
      }
    }
    if constexpr (context_type::template has<ipv6>) {
      // The IPv6 part's view to the parts that read it, and its changes to those that watch.
      auto& watch = part<ipv6>();
      std::apply([&](auto&... each) { (use_ipv6(each, watch.view()), ...); }, options_parts);
      use_ipv6(parts, watch.view()); // the fetcher6's resolver lists DHCPv6's servers
      watch.watch(&ipv6_changed, this);
    }
    if constexpr (context_type::template has<link_local>) // its addresses, as the lease's
      part<link_local>().watch(&address_changed, this);
    if constexpr (context_type::template has<mdns> &&
                  web_host::makes_identity<typename context_type::https_type>) {
      // The name mDNS answers for to the HTTPS part, whose certificate names it.
      using https_type = typename context_type::https_type;
      part<mdns>().watch_names(&option_part<https_type, context_type>::named, &part<https_type>());
    }
  }

  template <class Part>
  static void use_ipv6(Part& each, const web_host::ipv6_view& view) noexcept {
    if constexpr (requires { each.use_ipv6(view); })
      each.use_ipv6(view);
  }
  template <class Part>
  static void tell_ipv6(Part& each) noexcept {
    if constexpr (requires { each.ipv6_changed(); })
      each.ipv6_changed();
  }
  // The IPv6 part's watch saw a change (`self` is this): to every part that watches.
  static void ipv6_changed(void* self) noexcept {
    std::apply([](auto&... each) { (tell_ipv6(each), ...); },
               static_cast<bundle*>(self)->options_parts);
  }
  template <class Part>
  static void tell_address(Part& each) noexcept {
    if constexpr (requires { each.address_changed(); })
      each.address_changed();
  }
  // environment::address_changed (`self` is this): the fetcher's resolver at the
  // environment's DNS server now, and every part that watches told.
  static void address_changed(void* self) noexcept {
    auto* built = static_cast<bundle*>(self);
    if constexpr (application_type::fetches)
      built->parts.follow(*built->home);
    std::apply([](auto&... each) { (tell_address(each), ...); }, built->options_parts);
  }

  // The event log's events, or null without one.
  events_type* events() noexcept {
    if constexpr (std::is_void_v<log_option>)
      return nullptr;
    else
      return &part<log_option>().events();
  }

  static typename application_type::fetcher_type* pointer(parts_type& built) noexcept {
    if constexpr (application_type::fetches)
      return &built.fetch;
    else
      return nullptr;
  }
  // The NTP part's clock, or none.
  clock_type* clock() noexcept {
    if constexpr (application_type::clocked)
      return &part<web::ntp>().clock();
    else
      return nullptr;
  }
  template <class O>
  context_type context_of(environment& env, std::tuple<const Options&...> options) noexcept {
    return context_type{env, conn_pool, options, connections};
  }
  template <class O>
  option_part<O, context_type>& part() noexcept {
    return std::get<option_part<O, context_type>>(options_parts);
  }
  // The view's metrics hook (`self` is this), with web::metrics: the server's, the router's,
  // the HTTPS part's, HTTP/3's, the stack's and the mDNS part's counters, read now (no DHCP client:
  // the twin sets the lease).
  static void metrics_of(const void* self, web::server_metrics& out) noexcept {
    const auto* built = static_cast<const bundle*>(self);
    const environment& env = *built->home;
    web_host::fill_http(out, env.ex->now() - built->started, built->stats, built->app.stats());
    if constexpr (context_type::template has<web::h2>)
      web_host::fill_requests(out, built->counter.counts(), built->stats, env.h2);
    else
      web_host::fill_requests(out, built->counter.counts(), built->stats);
    if (env.https != nullptr)
      web_host::fill_tls(out, *env.https);
    if constexpr (context_type::template has<web::h3>)
      web_host::fill_h3(out, std::get<option_part<typename context_type::https_type, context_type>>(
                                 built->options_parts)
                                 .h3_part()
                                 .service);
    web_host::fill_stack(out, env.stack->stats());
    if constexpr (context_type::template has<mdns>)
      web_host::fill_mdns(out,
                          std::get<option_part<mdns, context_type>>(built->options_parts).stats());
    built->pools.fill_memory(out, built->pages.memory());
  }
  // With web::metrics, once the parts and the application are built: the bundle's pools, the
  // fetcher's when the table fetches, and each part's (its list_pools), into `pools`. The
  // stack's own pools are the test's, not the host's: not listed.
  void list_pools() noexcept {
    pools.add("conn", conn_pool);
    pools.add("resp", resp_pool);
    if constexpr (application_type::fetches) {
      pools.add("fetch dns", parts.resolver_pool);
      pools.add("fetch", parts.client_pool);
    }
    std::apply([&](const auto&... each) { (list_pools_of(each), ...); }, options_parts);
  }
  template <class Part>
  void list_pools_of(const Part& each) noexcept {
    if constexpr (requires { each.list_pools(pools); })
      each.list_pools(pools);
  }

  struct not_metered {};
  struct no_pools {};
  environment* home;    // the one run built this on, which owns it
  unsigned connections; // served at once over every port: env.connections, else the options'
  // The server's pools, growing by the environment's conn_pages and resp_pages as the load
  // asks.
  paged_buffer_pool<server_page_ref> conn_pool;
  paged_buffer_pool<server_page_ref> resp_pool;
  web_host::arena_pages pages; // the request arenas' memory, pages of env.arena_page_bytes
  parts_type parts;
  // Before the application, whose router may refer to the NTP part's clock.
  std::tuple<option_part<Options, context_type>...> options_parts;
  application_type app;
  http::server_config cfg = web_host::server_config();
  http::server_stats stats;
  // With web::metrics, the requests by version and status class; else empty.
  [[no_unique_address]] counter_type counter;
  served_type served; // the router, or the router with each request counted or logged
  // With web::metrics: when the bundle was built, /metrics' uptime_s counts from (set once).
  [[no_unique_address]] std::conditional_t<metered, time::instant, not_metered> started{};
  // With web::metrics: the pools /metrics' memory gauges read (list_pools, once).
  // (no_pools, not not_metered: two empty members of one type would take distinct bytes).
  [[no_unique_address]] std::conditional_t<metered, web_host::pool_registry, no_pools> pools;
};

// The accept loop, owning its listener: the listener closes when the server stops.
template <class Listener, class Router>
vtr::task<void> serve(Listener listener, exec::executor& ex, buffer_pool& conn_pool,
                      buffer_pool& resp_pool, Router& router, const http::server_config& cfg,
                      http::server_stats& stats, unsigned connections, alloc::arena_memory& memory,
                      io::cancel_token stop) {
  co_await http::serve(listener, ex, ex, conn_pool, resp_pool, router, cfg, stats, connections,
                       stop, vtr::default_frames, memory);
}

// Spawns `part`'s own task, when it has one.
template <class Part>
void start_part(Part& part, environment& env) {
  if constexpr (requires { part.run(env.stop); })
    env.ex->spawn(part.run(env.stop));
}

// Starts what `built` serves on `env` (see the header comment): 0, or 1 when a port cannot
// be listened on.
template <class Bundle>
int start(Bundle& built, environment& env) {
  env.server = &built.stats;
  env.router = &built.app.stats();
  env.arenas = &built.pages.memory();
  if (env.on_arenas != nullptr)
    env.on_arenas(*env.arenas);
  if constexpr (Bundle::application_type::fetches)
    env.fetches = &built.parts.fetch.stats();
  auto listener = Bundle::context_type::listen(*env.stack, env.port);
  if (!listener)
    return 1;
  std::apply([&](auto&... part) { (start_part(part, env), ...); }, built.options_parts);
  if constexpr (Bundle::secure) {
    auto& secure = built.template part<typename Bundle::context_type::https_type>();
    if (!secure.listening())
      return 1;
    secure.connect(built.app);
    env.ex->spawn(secure.serve(std::move(*listener), built.conn_pool, built.resp_pool,
                               built.served.get(), built.cfg, built.stats, built.pages.memory()));
  } else {
    env.ex->spawn(serve(std::move(*listener), *env.ex, built.conn_pool, built.resp_pool,
                        built.served.get(), built.cfg, built.stats, built.connections,
                        built.pages.memory(), env.stop));
  }
  return 0;
}

} // namespace sim_host

// Builds the application from the state among `args` on sim_host::current, with the host
// options among them, and starts serving it (see the header comment): 0, or 1 when a port
// cannot be listened on.
template <class Api, class... Args>
int run(Args&&... args) {
  return web_host::split_options(
      []<class... Options, class... State>(std::tuple<const Options&...> options,
                                           State&&... state) {
        sim_host::environment* env = sim_host::current;
        VTR_ASSERT(env != nullptr && env->stack != nullptr && env->ex != nullptr);
        using bundle_type = sim_host::bundle<Api, std::tuple<Options...>, std::decay_t<State>...>;
        auto* built = new bundle_type(*env, options, std::forward<State>(state)...);
        env->own(
            built, [](void* p) { delete static_cast<bundle_type*>(p); },
            &bundle_type::address_changed);
        return sim_host::start(*built, *env);
      },
      std::forward<Args>(args)...);
}

} // namespace vtr::web

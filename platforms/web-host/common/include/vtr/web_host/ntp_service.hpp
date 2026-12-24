// The NTP service every web host runs for web::ntp (ntp_option.hpp; decision 0108 items 8
// to 12, amendments A1 and A2): ntp's full client (decision 0056) on one UDP socket of the
// host's, over the host's timers, its pool of sources kept from the option's name by
// `ntp::pool` through the host's resolver (`dns::named_pool`), and the `web::wall_clock`
// the client disciplines, which a handler takes and the router sends as Date. The leap
// table is the one compiled into `timebase`. Each host wraps it in its option part
// (<vtr/web_host/host_ntp.hpp>) and runs `poll` and `keep` beside its server.
//
// Seeds: the client's nonces from the host's entropy (`seed`, no default). The client's
// adjustments and association events and the pool's changes go to the service's counters
// (`ntp_events`) and to `Reports` (reports.hpp: the host's event log, or nothing).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ntp/full_client.hpp>
#include <vtr/ntp/pool.hpp>
#include <vtr/ntp/snapshot.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/host_view.hpp>
#include <vtr/web/wall_clock.hpp>
#include <vtr/web_host/ntp_option.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web_host {

// What the service heard from the client and the pool.
struct ntp_events {
  std::uint64_t states = 0; // association state changes
  std::uint64_t kisses = 0; // kiss-o'-death replies (RATE, DENY, RSTR, other)
  std::uint64_t steps = 0, slews = 0;
  std::uint64_t added = 0, replaced = 0;
  ntp::source_state last_to = ntp::source_state::unused; // the last state change's
  // The stratum the last step gave the clock (0: no step yet; 16: none, no system peer). A
  // step comes before the discipline's update, so it is the system peer's plus one.
  std::uint8_t stepped_stratum = 0;
};

// No stability record: the application did not pass web::stability.
struct no_stability {};

// The service's stability record: `no_stability`, or with web::stability (`Records`)
// web_host::clock_stability_record, which <vtr/web_host/clock_stability.hpp> defines.
template <bool Records>
struct stability_record_for {
  using type = no_stability;
};
template <>
struct stability_record_for<true>;

// The service over the host's socket source `Sockets` (a legacy source: open() gives an io::result
// of a datagram socket), timers `Timers` and resolver `Resolver` (what dns::named_pool takes),
// reporting to `Reports`, keeping the clock's stability in `Stability` (decision 0116 item 6:
// `no_stability`, or a type with `slewed(offset_s, poll_log2, monotonic_time)`, `stepped()` and
// `fill(web::clock_stability&)`). Built once and never moved: the client, the pool and the clock
// refer to each other and to it.
template <class Sockets, class Timers, class Resolver, class Reports = no_reports,
          class Stability = no_stability>
class ntp_service {
  static constexpr bool records = !std::is_same_v<Stability, no_stability>;

public:
  using socket_type = typename Sockets::socket_type;
  using endpoint = typename socket_type::endpoint_type;
  // The disciplined clock as the client's TAI clock.
  struct clock_ref {
    const web::wall_clock* clock;
    [[nodiscard]] ntp::instant tai_now() const noexcept { return clock->tai_now(); }
  };
  using client_type = ntp::full_client<socket_type, Timers, clock_ref, web::ntp::max_servers>;
  // Reserve one slot for the optional local clock; remaining slots are pool members.
  // Both names keep their own DNS identity and use the same selection algorithm.
  class name_type {
  public:
    name_type(Resolver& resolver, const web::ntp& option)
        : primary_(resolver, option.name, ntp::port), local_(resolver, option.local, ntp::port),
          has_local_(option.local != nullptr) {}
    vtr::task<std::optional<dns::located_set>> resolve_all(std::span<endpoint> out,
                                                           io::cancel_token stop) {
      std::optional<dns::located_set> local;
      if (has_local_ && !out.empty())
        local = co_await local_.resolve_all(out.first(1), stop);
      const std::size_t n = local ? local->count : 0;
      auto pool = co_await primary_.resolve_all(out.subspan(n), stop);
      if (!local)
        co_return pool;
      if (pool) {
        local->count += pool->count;
        if (pool->expires < local->expires)
          local->expires = pool->expires;
      }
      co_return local;
    }

  private:
    dns::named_pool<Resolver> primary_, local_;
    bool has_local_;
  };
  using pool_type = ntp::pool<client_type, name_type, Timers, web::max_replaced_sources>;
  // status_of writes a row of time_status::sources per association.
  static_assert(web::ntp::max_servers <= web::max_time_sources,
                "web::time_status holds a row for each of web::ntp's associations");

  // `sockets`, `timers`, `resolver` and `option.name` must outlive this. Opens the NTP
  // socket; panics when it cannot (the host sized its stack for it: a bug).
  ntp_service(Sockets& sockets, Timers& timers, Resolver& resolver, const web::ntp& option,
              random::key seed)
      : timers_(&timers), option_(option), clock_(&raw_ns, &timers, leaps_, option.holdover_s),
        socket_(open_or_panic(sockets)),
        client_(socket_, timers, ref_, leaps_, pool_, engine_config(seed), client_stats_),
        name_(resolver, option),
        pool_keeper_(client_, name_, timers, pool_config(option), pool_stats_) {
    clock_.set_service(&hooks, this);
  }
  ntp_service(const ntp_service&) = delete;
  ntp_service& operator=(const ntp_service&) = delete;

  // Where the events go from now on (the host, once its event log is built).
  void report_to(const Reports& reports) noexcept { reports_ = reports; }

  // The client's polls until `stop`, each adjustment applied to the clock.
  vtr::task<void> poll(io::cancel_token stop) {
    (void)co_await client_.run(&adjusted, &heard, this, stop);
  }
  // The pool's upkeep until `stop`.
  vtr::task<void> keep(io::cancel_token stop) { co_await pool_keeper_.run(&changed, this, stop); }
  // Closes the socket, once poll has ended (a host whose stack goes first: the twin's).
  void close() noexcept { socket_.close(); }

  [[nodiscard]] web::wall_clock& clock() noexcept { return clock_; }
  [[nodiscard]] const client_type& client() const noexcept { return client_; }
  [[nodiscard]] const ntp::full_client_stats& client_stats() const noexcept {
    return client_stats_;
  }
  [[nodiscard]] const ntp::pool_stats& pool_stats() const noexcept { return pool_stats_; }
  [[nodiscard]] const ntp_events& events() const noexcept { return events_; }
  // With web::metrics: the client's pool to the host's `registry` (web_host::pool_registry).
  template <class Registry>
  void list_pools(Registry& registry) const noexcept {
    registry.add("ntp", pool_);
  }
  // With web::stability: `view` reads this service's stability record from now on (the
  // host, once the application is built; the service must outlive the view).
  void show_stability(web::host_view& view) const noexcept {
    static_assert(records, "show_stability: the service keeps no record (no web::stability)");
    view.show_stability(&stability_of, this);
  }

private:
  static std::int64_t raw_ns(const void* timers) noexcept {
    return static_cast<const Timers*>(timers)->now().ns;
  }
  static socket_type open_or_panic(Sockets& sockets) {
    auto socket = sockets.open();
    if (!socket)
      vtr::panic("web host: NTP cannot open a UDP socket");
    return std::move(*socket);
  }
  static ntp::engine_config engine_config(random::key seed) noexcept {
    return ntp::engine_config{.seed = seed};
  }
  static ntp::pool_config pool_config(const web::ntp& option) noexcept {
    ntp::pool_config c;
    c.servers = option.servers;
    return c;
  }
  static io::ipv6_endpoint as_v6(const endpoint& e) noexcept {
    if constexpr (std::is_same_v<endpoint, io::ipv6_endpoint>)
      return e;
    else
      return io::ipv6_endpoint(e);
  }

  // The clock's stratum at an adjustment (RFC 5905 11.2): the system's once it is
  // synchronized; before its first update (the first step) one more than the system peer's,
  // which the step was made from; with no system peer, none (nullopt).
  [[nodiscard]] std::optional<std::uint8_t> stratum_now() const noexcept {
    const ntp::server_status st = client_.status();
    if (st.synchronized)
      return st.stratum;
    const auto& engine = client_.state();
    if (!engine.has_system_peer())
      return std::nullopt;
    const unsigned peer = engine.source(engine.system_peer(), ref_.tai_now()).stratum;
    return static_cast<std::uint8_t>(peer + 1 > 15 ? 15 : peer + 1);
  }

  static void adjusted(void* ctx, const ntp::adjustment& a) noexcept {
    auto* self = static_cast<ntp_service*>(ctx);
    const auto& engine = self->client_.state();
    const std::optional<std::uint8_t> stratum = self->stratum_now();
    const std::uint8_t clock_stratum = stratum ? *stratum : std::uint8_t{16}; // 16: none
    self->clock_.adjust(a, engine.system_offset(), clock_stratum, engine.leap());
    if (a.what == ntp::adjustment::kind::stepped) {
      ++self->events_.steps;
      self->events_.stepped_stratum = clock_stratum;
    } else {
      ++self->events_.slews;
    }
    // A slew's offset is one phase sample at the system poll; a step starts a new series.
    if constexpr (records) {
      if (a.what == ntp::adjustment::kind::stepped)
        self->stability_.stepped();
      else if (a.what == ntp::adjustment::kind::slewed)
        self->stability_.slewed(engine.system_offset(), engine.poll(), self->timers_->now());
    }
    // The clock's offset now (the combined offset, less the step when it stepped: about
    // zero), not the adjustment's size, which the report carries; the stratum, 0 when there
    // is none. Then the wall time the clock gives now, if it gives one (a refused or held
    // adjustment of a clock never set gives none), so the log can show UTC.
    if constexpr (reports_anything<Reports>) {
      self->reports_.ntp_adjusted(a, engine.system_offset(), stratum ? *stratum : std::uint8_t{0});
      if (const auto wall = self->clock_.now())
        self->reports_.ntp_wall_time(wall->unix_ns);
      self->report_ensemble(a);
    }
  }
  // Report measured multi-source acquisition, then one later poll's refinement.
  void report_ensemble(const ntp::adjustment& adjustment) noexcept {
    if (adjustment.what == ntp::adjustment::kind::stepped) {
      ensemble_sources_ = 0;
      ensemble_refined_ = false;
      return;
    }
    if (adjustment.what != ntp::adjustment::kind::slewed)
      return;
    const auto snapshot = client_.snapshot();
    std::size_t count = 0;
    for (const auto& source : snapshot.sources)
      if (source.state == ntp::source_state::selected ||
          source.state == ntp::source_state::combined)
        ++count;
    if (count < 2)
      return;
    const auto now = timers_->now();
    const bool acquired = ensemble_sources_ == 0;
    if (!acquired &&
        (ensemble_refined_ ||
         now - ensemble_at_ < time::seconds(std::int64_t{1} << client_.state().poll())))
      return;
    reports_.ntp_ensemble(!acquired, count, client_.state().system_offset(),
                          snapshot.system.frequency);
    if (acquired) {
      ensemble_at_ = now;
      ensemble_sources_ = count;
    } else {
      ensemble_refined_ = true;
    }
  }
  static void heard(void* ctx, const ntp::association_event& e) noexcept {
    auto* self = static_cast<ntp_service*>(ctx);
    if (e.what == ntp::association_event::kind::kiss)
      ++self->events_.kisses;
    else if (e.what == ntp::association_event::kind::state) {
      ++self->events_.states;
      self->events_.last_to = e.to;
    }
    if constexpr (reports_anything<Reports>)
      self->report(e);
  }
  // An association event to the event log: a query's start and end (decision 0237), the
  // rest as lines of their own.
  void report(const ntp::association_event& e) noexcept
    requires reports_anything<Reports>
  {
    const io::ipv6_endpoint server = as_v6(client_.server(e.association));
    auto& query = queries_[e.association].op;
    switch (e.what) {
    case ntp::association_event::kind::queried:
      if (query.open())
        reports_.ntp_unanswered(query);
      query = reports_.ntp_query_started(server);
      break;
    case ntp::association_event::kind::replied:
      reports_.ntp_replied(query, e);
      break;
    case ntp::association_event::kind::kiss:
      reports_.ntp_kissed(query, e, server);
      break;
    case ntp::association_event::kind::state:
      if (e.to == ntp::source_state::unused && query.open())
        reports_.ntp_unanswered(query); // the server went with its query out
      reports_.ntp_association(e, server);
      break;
    }
  }
  static void changed(void* ctx, const ntp::pool_event<endpoint>& e) noexcept {
    auto* self = static_cast<ntp_service*>(ctx);
    if (e.what == ntp::pool_event<endpoint>::kind::added)
      ++self->events_.added;
    else
      ++self->events_.replaced;
    if constexpr (reports_anything<Reports>)
      self->reports_.ntp_pool(e.what == ntp::pool_event<endpoint>::kind::replaced, as_v6(e.server),
                              e.why);
  }

  // The status page's values (wall_clock::status).
  static void status_of(const void* ctx, web::time_status& out) noexcept {
    const auto* self = static_cast<const ntp_service*>(ctx);
    out.name = self->option_.name;
    out.wanted = self->option_.servers;
    const auto snap = self->client_.snapshot();
    out.system = snap.system;
    const time::instant now = self->timers_->now();
    for (std::size_t i = 0; i < web::ntp::max_servers; ++i) {
      if (snap.sources[i].state == ntp::source_state::unused)
        continue;
      auto& row = out.sources[out.source_count++];
      row.server = as_v6(snap.servers[i]);
      row.state = snap.sources[i];
      row.since_added = static_cast<double>((now - self->pool_keeper_.added_at(i)).ns) / 1e9;
    }
    // Newest first: the ring's entries before its next slot, backwards.
    const auto& held = self->pool_keeper_.replaced();
    for (std::size_t k = 0; k < held.size(); ++k) {
      const auto& h =
          held[(self->pool_keeper_.next_replaced() + held.size() - 1 - k) % held.size()];
      if (!h.used)
        continue;
      out.replaced[out.replaced_count++] = {.server = as_v6(h.server),
                                            .ago = static_cast<double>((now - h.when).ns) / 1e9,
                                            .why = h.why};
    }
    out.pool = self->pool_stats_;
  }
  // /now's Retry-After: the seconds to the client's next request, or with no source (no
  // lookup answered yet, the name failing, every source replaced) to the pool's next
  // lookup, which adds the sources whose first requests go at once; 1 when that is due.
  static std::uint32_t next_poll_s(const void* ctx) noexcept {
    const auto* self = static_cast<const ntp_service*>(ctx);
    time::instant due = self->client_.next_due();
    if (due == time::instant::max())
      due = self->pool_keeper_.next_lookup();
    const time::instant now = self->timers_->now();
    if (!(now < due))
      return 1;
    const std::int64_t s = ((due - now).ns + 999'999'999) / 1'000'000'000;
    return s > 0xffff'ffff ? 0xffff'ffffu : static_cast<std::uint32_t>(s);
  }
  // /stability's values (web::host_view::stability), with a record only.
  static void stability_of(const void* ctx, web::clock_stability& out) noexcept {
    static_cast<const ntp_service*>(ctx)->stability_.fill(out);
  }
  static constexpr web::wall_clock::service_hooks hooks{&status_of, &next_poll_s};

  Timers* timers_;
  web::ntp option_;
  timebase::leap_table leaps_ = timebase::leap_table::builtin();
  web::wall_clock clock_;
  clock_ref ref_{&clock_};
  // A request out, replies in (48 bytes each); from the system pages on first use.
  paged_buffer_pool<> pool_{128};
  socket_type socket_;
  ntp::full_client_stats client_stats_{};
  ntp::pool_stats pool_stats_{};
  ntp_events events_{};
  std::size_t ensemble_sources_ = 0;
  time::instant ensemble_at_{};
  bool ensemble_refined_ = false;
  [[no_unique_address]] Reports reports_{}; // set by report_to
  // With the event log, each association's open query (report: from its send to its reply,
  // kiss or the next send; unended when the service goes); without, empty.
  struct no_queries {};
  [[no_unique_address]] std::conditional_t<
      reports_anything<Reports>,
      std::array<unended<decltype(std::declval<const Reports&>().ntp_query_started(
                     io::ipv6_endpoint{}))>,
                 web::ntp::max_servers>,
      no_queries> queries_{};
  // The clock's stability, fed by `adjusted` (empty without web::stability).
  [[no_unique_address]] Stability stability_{};
  client_type client_;
  name_type name_;
  pool_type pool_keeper_;
};

} // namespace vtr::web_host

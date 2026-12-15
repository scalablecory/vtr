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

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vtr/core/panic.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/address.hpp>
#include <vtr/ntp/full_client.hpp>
#include <vtr/ntp/pool.hpp>
#include <vtr/ntp/snapshot.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/random/generator.hpp>
#include <vtr/time/time.hpp>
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
};

// The service over the host's socket source `Sockets` (a legacy source: open() gives an
// io::result of a datagram socket), timers `Timers` and resolver `Resolver` (what
// dns::named_pool takes), reporting to `Reports`. Built once and never moved: the client,
// the pool and the clock refer to each other and to it.
template <class Sockets, class Timers, class Resolver, class Reports = no_reports>
class ntp_service {
public:
  using socket_type = typename Sockets::socket_type;
  using endpoint = typename socket_type::endpoint_type;
  // The disciplined clock as the client's TAI clock.
  struct clock_ref {
    const web::wall_clock* clock;
    [[nodiscard]] ntp::instant tai_now() const noexcept { return clock->tai_now(); }
  };
  using client_type = ntp::full_client<socket_type, Timers, clock_ref, web::ntp::max_servers>;
  using name_type = dns::named_pool<Resolver>;
  using pool_type = ntp::pool<client_type, name_type, Timers, web::max_replaced_sources>;

  // `sockets`, `timers`, `resolver` and `option.name` must outlive this. Opens the NTP
  // socket; panics when it cannot (the host sized its stack for it: a bug).
  ntp_service(Sockets& sockets, Timers& timers, Resolver& resolver, const web::ntp& option,
              random::key seed)
      : timers_(&timers), option_(option), clock_(&raw_ns, &timers, leaps_, option.holdover_s),
        socket_(open_or_panic(sockets)),
        client_(socket_, timers, ref_, leaps_, pool_, engine_config(seed), client_stats_),
        name_(resolver, option.name, ntp::port),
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

  static void adjusted(void* ctx, const ntp::adjustment& a) noexcept {
    auto* self = static_cast<ntp_service*>(ctx);
    const auto& engine = self->client_.state();
    const ntp::server_status st = self->client_.status();
    self->clock_.adjust(a, engine.system_offset(), st.stratum, engine.leap());
    if (a.what == ntp::adjustment::kind::stepped)
      ++self->events_.steps;
    else
      ++self->events_.slews;
    // The clock's offset now (the combined offset, less the step when it stepped: about
    // zero), not the adjustment's size, which the report carries; the stratum only once the
    // engine has a system peer again (a step clears the associations: 0).
    if constexpr (reports_anything<Reports>)
      self->reports_.ntp_adjusted(a, engine.system_offset(),
                                  st.synchronized ? st.stratum : std::uint8_t{0});
  }
  static void heard(void* ctx, const ntp::association_event& e) noexcept {
    auto* self = static_cast<ntp_service*>(ctx);
    if (e.what == ntp::association_event::kind::kiss)
      ++self->events_.kisses;
    else {
      ++self->events_.states;
      self->events_.last_to = e.to;
    }
    if constexpr (reports_anything<Reports>)
      self->reports_.ntp_association(e, as_v6(self->client_.server(e.association)));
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
  static std::uint32_t next_poll_s(const void* ctx) noexcept {
    const auto* self = static_cast<const ntp_service*>(ctx);
    const time::instant due = self->client_.next_due();
    const time::instant now = self->timers_->now();
    if (due == time::instant::max() || !(now < due))
      return 1;
    const std::int64_t s = ((due - now).ns + 999'999'999) / 1'000'000'000;
    return s > 0xffff'ffff ? 0xffff'ffffu : static_cast<std::uint32_t>(s);
  }
  static constexpr web::wall_clock::service_hooks hooks{&status_of, &next_poll_s};

  Timers* timers_;
  web::ntp option_;
  timebase::leap_table leaps_ = timebase::leap_table::builtin();
  web::wall_clock clock_;
  clock_ref ref_{&clock_};
  fixed_buffer_pool<128, 8> pool_; // a request out, replies in (48 bytes each)
  socket_type socket_;
  ntp::full_client_stats client_stats_{};
  ntp::pool_stats pool_stats_{};
  ntp_events events_{};
  [[no_unique_address]] Reports reports_{}; // set by report_to
  client_type client_;
  name_type name_;
  pool_type pool_keeper_;
};

} // namespace vtr::web_host

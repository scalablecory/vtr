// What a host's reported lookup gives its resolver to follow what the lookup waits on
// (decision 0244 amendment A4, dns::lookup_watch): each wait for a server's answer goes to
// the lookup's operation as `Reports::lookup_waiting(op, server, until)`, a wait aside that
// /log and the display show. The resolvers that report their lookups (reported_resolver.hpp,
// lease_resolver.hpp, listed_resolver.hpp) pass one only when both sides take it
// (reports_waits): a dns::resolver, and Reports of the event log (reports.hpp's
// events_reports). The fetcher's dns_hook reports no waits.
#pragma once

#include <cstdint>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web_host {

// The watch: `reports` and `op` (the lookup's operation) outlive the lookup it is given to.
template <class Reports, class Op>
struct reported_waits {
  const Reports* reports;
  Op* op;
  // `Wait` is the resolver's dns::lookup_wait.
  template <class Wait>
  void waiting(const Wait& started) noexcept {
    reports->lookup_waiting(*op, started.server.address(), started.until);
  }
  // Writes nothing: the next wait or the lookup's end takes the wait away.
  void waited() noexcept {}
};

// Whether a lookup through `Resolver`, its operation `Op` reported to `Reports`, is given a
// reported_waits.
template <class Resolver, class Reports, class Op>
inline constexpr bool reports_waits =
    requires(Resolver& resolver, reported_waits<Reports, Op>& watch, const Reports& reports, Op& op,
             typename Resolver::endpoint server) {
      resolver.resolve("", std::uint16_t{}, io::cancel_token{}, watch);
      reports.lookup_waiting(op, server.address(), time::instant{});
    };

} // namespace vtr::web_host

// A resolver that reports each answer (reports.hpp): the Linux and simulated hosts' NTP
// services resolve through it when the host has the event log (`reported_t` picks the
// resolver itself without one), and their fetchers always, through a dns_hook (the UEFI
// host's lease_resolver reports itself).
#pragma once

#include <cstdint>
#include <type_traits>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/web_host/lookup_waits.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web_host {

// `Resolver` (a dns::connector's resolver) with each answer reported to `Reports`.
template <class Resolver, class Reports>
class reported_resolver {
public:
  using endpoint = typename Resolver::endpoint; // for dns::named_endpoint and named_pool

  // `resolver` must outlive this.
  explicit reported_resolver(Resolver& resolver) noexcept : resolver_(&resolver) {}

  // Where the answers go from now on (the host, once its event log is built).
  void report_to(const Reports& reports) noexcept { reports_ = reports; }

  // As Resolver::resolve, and the lookup reported as an operation (decision 0244): its start
  // before, its answer after. `parent`, when given, is the operation the lookup is for (a
  // web::cause from dns::connector's context), passed to the report.
  template <class... Parent>
  vtr::task<dns::result> resolve(const char* name, std::uint16_t type, io::cancel_token stop,
                                 Parent... parent)
    requires(sizeof...(Parent) <= 1)
  {
    auto op = reports_.lookup_started(name, type, parent...);
    dns::result answer;
    if constexpr (reports_waits<Resolver, Reports, decltype(op)>) { // lookup_waits.hpp
      reported_waits<Reports, decltype(op)> watch{&reports_, &op};
      answer = co_await resolver_->resolve(name, type, stop, watch);
    } else {
      answer = co_await resolver_->resolve(name, type, stop);
    }
    reports_.answered(op, name, type, answer);
    co_return answer;
  }

private:
  Resolver* resolver_;
  Reports reports_{};
};

// What a part keeps beside its resolver when it reports nothing: nothing.
struct unreported {
  template <class Resolver>
  explicit unreported(Resolver& /*resolver*/) noexcept {}
};

// What a part keeps beside `Resolver` to report to `Reports`: a reported_resolver, or
// nothing when Reports reports nothing (the part resolves through Resolver itself: no
// wrapper, no coroutine).
template <class Resolver, class Reports>
using reporter_t =
    std::conditional_t<reports_anything<Reports>, reported_resolver<Resolver, Reports>, unreported>;
// What such a part resolves through.
template <class Resolver, class Reports>
using reported_t =
    std::conditional_t<reports_anything<Reports>, reported_resolver<Resolver, Reports>, Resolver>;

} // namespace vtr::web_host

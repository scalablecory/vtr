// A resolver that reports each answer to the DNS hook (reports.hpp): the Linux and simulated
// hosts' fetchers and NTP services resolve through it (the UEFI host's lease_resolver
// reports itself). With
// no event log the hook is empty and an answer is only passed on.
#pragma once

#include <cstdint>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/web_host/reports.hpp>

namespace vtr::web_host {

// `Resolver` (a dns::connector's resolver) with each answer reported.
template <class Resolver>
class reported_resolver {
public:
  using endpoint = typename Resolver::endpoint; // for dns::named_endpoint and named_pool

  // `resolver` must outlive this.
  explicit reported_resolver(Resolver& resolver) noexcept : resolver_(&resolver) {}

  // As Resolver::resolve, and the answer reported.
  vtr::task<dns::result> resolve(const char* name, std::uint16_t type, io::cancel_token stop) {
    dns::result answer = co_await resolver_->resolve(name, type, stop);
    report_answer(name, type, answer);
    co_return answer;
  }

private:
  Resolver* resolver_;
};

} // namespace vtr::web_host

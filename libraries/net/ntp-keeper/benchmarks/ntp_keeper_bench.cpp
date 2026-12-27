// What a call of ntp::ask computes, and what a reading of the time costs that its answer gives.
#include <array>
#include <cstddef>
#include <vtr/bench/bench.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/ntp/detail/asking.hpp>

using namespace vtr;

namespace {

constexpr auto server = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1);

// One question and an answer that is believed, 20 ms later.
ntp::answer one_exchange(std::uint64_t seed) {
  ntp::detail::asking plan({}, {seed, 2}, {});
  plan.found(server);
  plan.looked_up();
  plan.looked_up();
  const auto question = plan.next({});
  ntp::packet says;
  says.mode = 4;
  says.stratum = 1;
  says.precision = -20;
  says.origin = ntp::decode(question.question)->transmit;
  says.receive = says.transmit = {4'000'000'000, 0};
  std::array<std::byte, ntp::packet_size> bytes;
  (void)ntp::encode(says, bytes);
  plan.heard(bytes, question.to, time::instant{} + time::milliseconds(20));
  VTR_ASSERT(plan.result().has_value());
  return *plan.result();
}

} // namespace

BENCHMARK("ntp::ask: a question and its answer, without the network", n) {
  for (std::uint64_t i = 0; i < n; ++i)
    bench::do_not_optimize(one_exchange(i));
}

BENCHMARK("ntp::answer: at(now)", n) {
  const ntp::answer told = one_exchange(1);
  time::instant now = told.when;
  for (std::uint64_t i = 0; i < n; ++i) {
    now = now + time::microseconds(1);
    bench::do_not_optimize(told.at(now));
  }
}

VTR_BENCH_MAIN

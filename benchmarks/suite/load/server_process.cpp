#include "server_process.hpp"

#include <algorithm>

namespace load {

allowance allowance_of(std::span<const processor_set> first,
                       std::span<const processor_set> others) {
  std::vector<processor_set> kinds; // each once
  const auto together = [&kinds](std::span<const processor_set> threads) {
    processor_set all;
    for (const processor_set& each : threads) {
      all |= each;
      if (std::find(kinds.begin(), kinds.end(), each) == kinds.end())
        kinds.push_back(each);
    }
    return all;
  };
  const processor_set given = together(first);
  const processor_set all = given | together(others);
  std::size_t with_repeats = 0;
  for (const processor_set& each : kinds)
    with_repeats += each.count();
  allowance out{.given = given.count(), .all = all.count()};
  if (out.all == out.given)
    return out;
  out.threads_agree = with_repeats == out.all; // no processor is in two kinds
  if (out.threads_agree || out.given == 0)     // 0: the first threads have ended
    out.given = out.all;
  return out;
}

std::optional<std::uint64_t> lost_between(const datagram_losses& before,
                                          const datagram_losses& after) {
  if (before.empty() || after.empty())
    return std::nullopt;
  std::uint64_t lost = 0;
  for (const auto& [socket, now] : after) {
    const auto old = before.find(socket);
    lost += now - (old == before.end() || old->second > now ? 0 : old->second);
  }
  return lost;
}

server_work work_between(const server_times& before, const server_times& after) {
  using vtr::time::duration;
  duration computed{};
  duration children{};
  for (const auto& [number, now] : after.processes) {
    const auto old = before.processes.find(number);
    const server_times::process was =
        old == before.processes.end() ? server_times::process{} : old->second;
    computed = computed + (now.computed - was.computed);
    children = children + (now.children - was.children);
  }
  // A child that has ended since brings its whole life, also what it had done before.
  for (const auto& [number, was] : before.processes)
    if (!after.processes.contains(number))
      children = children - was.computed - was.children;
  computed = computed + std::max(children, duration{});

  const auto took = static_cast<double>(std::max<std::int64_t>(after.at_ns - before.at_ns, 1));
  server_work out;
  out.computed = computed;
  out.processors = static_cast<double>(computed.ns) / took;
  double waited = 0;
  for (const auto& [number, now] : after.threads) {
    const auto old = before.threads.find(number);
    const server_times::thread was =
        old == before.threads.end() ? server_times::thread{} : old->second;
    out.busiest =
        std::max(out.busiest, static_cast<double>((now.computed - was.computed).ns) / took);
    waited += static_cast<double>((now.waited - was.waited).ns);
  }
  if (waited > 0)
    out.in_line = waited / (waited + static_cast<double>(computed.ns));
  return out;
}

} // namespace load

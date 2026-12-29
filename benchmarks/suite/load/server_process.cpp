#include "server_process.hpp"

#include <algorithm>

namespace load {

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

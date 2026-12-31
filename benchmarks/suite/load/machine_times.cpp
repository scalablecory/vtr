#include "machine_times.hpp"
#include "patience.hpp"
#include "probe.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/json/json.hpp>
#include <vtr/net/run.hpp>
#include <vtr/time/time.hpp>

namespace load {
namespace {

struct counters {
  std::vector<std::vector<std::int64_t>> busy_ns; // of each core: busy, elapsed
  std::optional<machine_work> machine;
  static constexpr auto json = vtr::json::members();
};

// What `what.to` answers with status 200; else empty.
template <class Net>
vtr::task<std::string> text_from(Net& net, const options& what, const belief& whom,
                                 vtr::io::ipv6_endpoint at) {
  vtr::io::cancel_source late;
  const patience limit(net.loop(), late, probe_within);
  right_answer got;
  detail::one_answer came;
  try {
    if (what.speaks == protocol::http3) {
      quic_network<Net> by_quic(net, what.to.host, whom, 1,
                                http3::common::most_of_one(what.to, false));
      if (auto way = co_await by_quic.connect(at, late.token()))
        came = co_await detail::ask_by_quic(*way, what.to, got, {}, late.token());
    } else if (auto way = co_await net.connect(at, late.token()); !way) {
      co_return "";
    } else if (what.to.secure) {
      auto safe =
          co_await secured(net, *std::move(way), what.to.host, whom, what.speaks, late.token());
      if (safe && agreed(*safe, what.speaks))
        came = co_await detail::ask(*safe, what, got, {}, late.token());
    } else {
      came = co_await detail::ask(*way, what, got, {}, late.token());
    }
  } catch (const vtr::failure&) { // it is gone, or has no room for one more connection
    co_return "";
  }
  if (!came.whole || got.status != 200)
    co_return "";
  co_return std::move(got.content);
}

} // namespace

std::optional<server_times> read_machine_times(std::string_view text) {
  auto read = vtr::json::read<counters>(text);
  if (!read || read->busy_ns.empty())
    return std::nullopt;
  server_times out;
  for (const std::vector<std::int64_t>& core : read->busy_ns) {
    if (core.size() != 2 || core[0] < 0 || core[1] < core[0] || core[1] != read->busy_ns[0][1])
      return std::nullopt;
    const vtr::time::duration busy = vtr::time::nanoseconds(core[0]);
    out.at_ns = core[1];
    out.processes[0].computed = out.processes[0].computed + busy;
    out.threads[static_cast<int>(out.threads.size())].computed = busy;
  }
  if (read->machine && read->machine->cores.size() != read->busy_ns.size())
    return std::nullopt;
  out.machine = std::move(read->machine);
  return out;
}

std::optional<server_times> machine_times(const options& what, const belief& whom,
                                          const vtr::io::ipv6_endpoint& at) {
  options asks = what;
  asks.to.path = "/counters";
  return read_machine_times(
      vtr::net::run([&](auto& net) { return text_from(net, asks, whom, at); }));
}

} // namespace load

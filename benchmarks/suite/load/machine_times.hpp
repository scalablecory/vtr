// What a server without an operating system computed. Nobody outside sees that, so the machine is
// asked: `busy_ns` of `GET /counters` in ../contract.md.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/io/address.hpp>
#include <vtr/time/time.hpp>

#include "options.hpp"
#include "secure.hpp"
#include "server_process.hpp"

namespace load {

// The machine's answer as the times of one process with a thread for each core, by the machine's
// own clock. Nothing when it is no such answer, or has no cores, as that of a server that is a
// program.
[[nodiscard]] std::optional<server_times> read_machine_times(std::string_view text);

// Asks the server at `at`, on a new connection and by the protocol of `what`. Nothing: it is no
// machine, or did not answer within probe_within. Throws: what the system does when it gives no
// sockets.
[[nodiscard]] std::optional<server_times> machine_times(const options& what, const belief& whom,
                                                        const vtr::io::ipv6_endpoint& at);

// Whether two such answers tell of a run of `whole`: a tenth of it lies between them, and the last
// one came before the load's end, or so little later that the machine's rest is a small part of
// their share. A connection whose first packet was lost has its answer a second late. All times are
// counted from the run's begin.
[[nodiscard]] constexpr bool in_the_run(vtr::time::duration whole, vtr::time::duration first_came,
                                        vtr::time::duration last_asked,
                                        vtr::time::duration last_came) noexcept {
  const std::int64_t between = last_asked.ns - first_came.ns;
  return between >= whole.ns / 10 && last_came.ns - whole.ns <= between / 20;
}

} // namespace load

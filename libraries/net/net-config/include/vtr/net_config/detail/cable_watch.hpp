// A net::machine whose cable was put in again may be in another network, or missed what was said in
// this one: whoever keeps something about the neighbors is told of it (RFC 6762 8, 10.2).
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

// Calls `call()` each time that the cable is in anew, or a card with another hardware address
// counts as such, until `stop`.
template <class Machine, class Call>
task<void> each_time_cable_is_in(Machine& net, Call call, io::cancel_token stop) {
  time::instant seen = net.cable_since();
  while (!stop.requested()) {
    (void)co_await net.loop().sleep_for(io::link_look_period, stop);
    const time::instant since = net.cable_since();
    if (since == seen || !net.has_cable())
      continue;
    seen = since;
    call();
  }
}

} // namespace vtr::net::detail

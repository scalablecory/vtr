// What an address object told, in order: for the tests of the three.
#pragma once

#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net_config/address_state.hpp>
#include <vtr/time/time.hpp>

// Runs `address` until `stop` beside a task that writes down each new state.
template <class Address, class State>
class address_history {
public:
  struct entry {
    double at; // seconds of the network's time
    State state;
  };
  std::vector<entry> told;

  vtr::task<void> follow(Address& address, vtr::exec::executor& loop, vtr::io::cancel_token stop) {
    vtr::io::linked_cancel_source both(stop);
    co_await vtr::exec::when_all(both.source(), address.run(both.token()),
                                 write_down(address, loop, both.token()));
  }

  [[nodiscard]] const State& last() const { return told.back().state; }
  // Whether a state without an address gave `why` as its trouble, from `since` on.
  [[nodiscard]] bool had(vtr::net::address_trouble why, double since = 0) const {
    for (const entry& each : told)
      if (each.at >= since && each.state.trouble == why)
        return true;
    return false;
  }
  // The states with an address, in order, one after another only once.
  [[nodiscard]] std::vector<typename State::address_type> addresses() const {
    std::vector<typename State::address_type> all;
    for (const entry& each : told)
      if (!each.state.address.is_any() && (all.empty() || !(all.back() == each.state.address)))
        all.push_back(each.state.address);
    return all;
  }

private:
  vtr::task<void> write_down(Address& address, vtr::exec::executor& loop,
                             vtr::io::cancel_token stop) {
    State seen = address.now();
    told.push_back({static_cast<double>(loop.now().ns) * 1e-9, seen});
    while (const auto next = co_await address.wait_for_change(seen, stop)) {
      seen = *next;
      told.push_back({static_cast<double>(loop.now().ns) * 1e-9, seen});
    }
  }
};

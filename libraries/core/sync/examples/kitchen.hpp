// The part of the kitchen timer that its test runs too.
#pragma once

#include <cstdio>
#include <string>
#include <utility>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/sync/mailbox.hpp>

using namespace vtr;

// guide: kitchen
struct dish {
  std::string name;
  int seconds;
};
using orders = sync::mailbox<dish>;

task<void> cook(exec::executor& clock, dish on_stove) {
  co_await clock.sleep_for(time::seconds(on_stove.seconds));
  std::printf("%s: ready\n", on_stove.name.c_str());
}

task<void> take_orders(exec::executor& clock, orders& typed, exec::open_scope& stove) {
  while (auto next = co_await typed.receive()) // empty when the thread is done
    stove.start(cook(clock, std::move(*next)));
}

inline task<void> kitchen(exec::executor& clock, orders& typed) {
  co_await exec::with_scope(
      [&](exec::open_scope& stove) { return take_orders(clock, typed, stove); });
}
// guide: end

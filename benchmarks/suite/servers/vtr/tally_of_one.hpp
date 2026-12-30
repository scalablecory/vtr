// tally.hpp for an image, which runs on one core: what that has counted is the sum.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/sync/sync.hpp>

#include "models.hpp"

namespace shop {

using namespace vtr;

struct post_office {};

class tally {
public:
  explicit tally(auto& network) : never_(network.loop()) {}

  // Nobody else asks.
  task<void> answer(post_office&, auto, io::cancel_token stop) { (void)co_await never_.wait(stop); }
  static task<counters> of_all(post_office&, counters mine) { co_return mine; }

private:
  sync::event never_;
};

} // namespace shop

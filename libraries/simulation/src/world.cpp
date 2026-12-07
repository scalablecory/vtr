#include <vtr/coro/detached.hpp>
#include <vtr/sim/world.hpp>

#include <algorithm>

namespace vtr::sim {

void world::at(vtr::time::instant when, std::function<void()> fn) {
  if (when < now_)
    when = now_;
  events_.push_back({when, seq_++, std::move(fn)});
  std::push_heap(events_.begin(), events_.end(), later{});
}

bool world::run_due() {
  bool any = false;
  while (!events_.empty() && events_.front().when <= now_) {
    std::pop_heap(events_.begin(), events_.end(), later{});
    event e = std::move(events_.back());
    events_.pop_back();
    e.fn();
    any = true;
  }
  return any;
}

bool world::poll() { return run_due(); }

void world::wait(vtr::time::instant deadline) {
  if (run_due())
    return;
  vtr::time::instant next = next_event();
  vtr::time::instant target = std::min(next, deadline);
  if (target == vtr::time::instant::max())
    return; // nothing will ever happen; the caller detects the stall
  if (target > now_)
    now_ = target;
  run_due();
}

namespace {
struct done_hook : vtr::detached_hook {
  bool done = false;
};
} // namespace

bool world::run(vtr::task<void> t, vtr::time::duration limit) {
  done_hook hook;
  hook.on_done = [](vtr::detached_hook* h) noexcept { static_cast<done_hook*>(h)->done = true; };
  const vtr::time::instant end = now_ + limit;
  vtr::start_detached(std::move(t), &hook);
  while (!hook.done) {
    if (run_due())
      continue;
    if (events_.empty() || next_event() > end)
      return false;
    now_ = next_event();
  }
  return true;
}

void world::trace(std::string_view kind, std::uint64_t a, std::uint64_t b) noexcept {
  auto mix = [this](std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
      hash_ ^= (v >> (8 * i)) & 0xff;
      hash_ *= 0x100000001b3ull;
    }
  };
  mix(static_cast<std::uint64_t>(now_.ns));
  for (char c : kind) {
    hash_ ^= static_cast<unsigned char>(c);
    hash_ *= 0x100000001b3ull;
  }
  mix(a);
  mix(b);
  ++trace_count_;
  if (sink_)
    sink_(now_, kind, a, b);
}

} // namespace vtr::sim

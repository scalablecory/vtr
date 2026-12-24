#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/sim/world.hpp>

#include <algorithm>
#include <cstdio>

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
    return; // nothing will ever happen: stalled()
  if (target > now_)
    now_ = target;
  run_due();
}

namespace {
void append_seconds(std::string& out, vtr::time::instant t) {
  char text[32];
  std::snprintf(text, sizeof text, "%lld.%06lld s", static_cast<long long>(t.ns / 1'000'000'000),
                static_cast<long long>(t.ns % 1'000'000'000 / 1000));
  out += text;
}
} // namespace

void append_wait(std::string& out, std::string_view what, vtr::time::instant since) {
  out += "  ";
  out += what;
  out += ", since ";
  append_seconds(out, since);
  out += '\n';
}

void world::add(wait_lister& lister) noexcept {
  lister.next_ = listers_;
  listers_ = &lister;
}

void world::remove(wait_lister& lister) noexcept {
  wait_lister** at = &listers_;
  while (*at != nullptr && *at != &lister)
    at = &(*at)->next_;
  if (*at != nullptr)
    *at = lister.next_;
}

std::string world::who_waits() const {
  std::string out;
  for (const wait_lister* l = listers_; l != nullptr; l = l->next_)
    l->list_waits(out);
  return out;
}

void world::stalled(std::size_t spawned) const {
  if (!events_.empty())
    return;
  std::string text = "nothing can happen any more in the simulated world of seed ";
  text += std::to_string(seed_);
  text += ": no event is scheduled and no timer is armed at ";
  append_seconds(text, now_);
  text += ", but the loop's work has not ended. Spawned tasks still alive: ";
  text += std::to_string(spawned);
  text += ".\n";
  const std::string waits = who_waits();
  if (waits.empty())
    text += "No task waits for a simulated device.\n";
  else
    text += "Tasks wait for simulated devices:\n" + waits;
  if (trace_count_ != 0) {
    text += "The last trace record: ";
    text += last_kind_;
    text += " at ";
    append_seconds(text, last_trace_);
    text += ".\n";
  }
  text += "A task not listed waits for another task (an event, a queue, a scope, a when_all). "
          "Look for who should wake it, and with world::set_trace_sink at what happened before.";
  vtr::panic(text.c_str());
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
  if (!vtr::start_detached(std::move(t), &hook))
    vtr::raise<vtr::out_of_space>(vtr::errc::no_space);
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
  last_trace_ = now_;
  const std::size_t kept = std::min(kind.size(), sizeof last_kind_ - 1);
  std::copy_n(kind.data(), kept, last_kind_);
  last_kind_[kept] = '\0';
  if (sink_)
    sink_(now_, kind, a, b);
}

} // namespace vtr::sim

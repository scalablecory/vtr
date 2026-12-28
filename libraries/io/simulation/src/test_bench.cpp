#include <vtr/sim/test_bench.hpp>

#include <vtr/core/panic.hpp>
#include <vtr/sim/search.hpp>

namespace vtr::sim {

datagram_network& test_bench::network() {
  if (!network_)
    network_.emplace(devices);
  return *network_;
}

datagram_socket test_bench::socket(std::string_view who, std::uint16_t port) {
  VTR_ASSERT(machines_ < 254);
  const io::ipv4_endpoint at{
      io::ipv4_address::from_octets(10, 0, 0, static_cast<std::uint8_t>(++machines_)), port};
  name(at, who);
  return datagram_socket::bind(network(), at);
}

datagram_config test_bench::any_weather() noexcept {
  // A fault that is always there hides what goes wrong without it.
  const auto share = [this](double most) {
    return dice().chance(0.5) ? 0.0 : most * static_cast<double>(dice().below(1001)) / 1000;
  };
  datagram_config weather;
  weather.latency = between(vtr::time::milliseconds(1), vtr::time::milliseconds(200));
  weather.loss = share(0.4);
  weather.duplicate = share(0.3);
  if (dice().chance(0.5))
    weather.jitter = between(vtr::time::milliseconds(1), vtr::time::seconds(2));
  return weather;
}

void test_bench::after(vtr::time::duration time, std::string_view what, std::function<void()> act) {
  plan(what);
  ++ahead_;
  world.after(time, [this, what = std::string(what), act = std::move(act)] {
    --ahead_;
    happens(what);
    act();
  });
}
void test_bench::when(std::function<bool()> is_time, std::string_view what,
                      std::function<void()> act) {
  plan(what);
  awaited_.push_back({std::move(is_time), std::string(what), std::move(act)});
}
void test_bench::always(std::function<bool()> holds, std::string_view rule) {
  always_.push_back({std::move(holds), std::string(rule)});
}

void test_bench::start(const char* who, task<void> t) {
  must(!over_, "start() comes before run(), which ends every task");
  must(loop.spawn(std::move(t), who), "there is memory to start a task");
  detail::tasks_left(true);
}

test_bench::task_end* test_bench::begin_task(task<void> t) {
  must(!over_, "run() comes once, at the end; run_first() is for what goes before");
  detail::tasks_left(false); // the loop turns them now
  // On the heap, for a task that does not end keeps it.
  auto* const hook = new task_end;
  hook->on_done = [](detached_hook* h) noexcept { static_cast<task_end*>(h)->done = true; };
  must(start_detached(std::move(t), hook), "there is memory to start a task");
  return hook;
}

void test_bench::after_turn() {
  ++turns_;
  for (std::size_t i = 0; i < awaited_.size(); ++i) // `act` may add one
    if (awaited_[i].is_time && awaited_[i].is_time()) {
      const occasion now = std::exchange(awaited_[i], {});
      fold(turns_); // much can happen at one time: each block of a write to a card
      happens(now.what);
      now.act();
    }
  for (const auto& [holds, rule] : always_)
    must(holds(), rule);
}

void test_bench::must_be_done(end how) {
  if (how == end::done) {
    detail::tasks_left(!no_task_left());
    return;
  }
  std::string waits = world.who_waits(); // "  WHAT, since T s", a line for each
  for (std::size_t from = 0, to = 0; (to = waits.find('\n', from)) != waits.npos; from = to + 1)
    note("still waits: {}", waits.substr(from + 2, to - from - 2));
  const bool closed = closing_.requested();
  switch (how) {
  case end::stuck:
    broken(closed ? "every started task ends when closing() is told; one waits, and nothing can "
                    "happen any more"
                  : "it ends; it waits, and nothing can happen any more");
  case end::spinning:
    broken("it ends; it goes round and round, and the clock stands still");
  default:
    broken(detail::filled(closed ? "every started task ends when closing() is told; one has not "
                                   "in {}"
                                 : "it ends; it has not in {}",
                          {detail::shown(limit)}));
  }
}

void test_bench::tell_closing() {
  if (!no_task_left())
    note_line("closing() is told");
  closing_.request_cancel();
}

} // namespace vtr::sim

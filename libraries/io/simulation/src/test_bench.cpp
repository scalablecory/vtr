#include <vtr/sim/test_bench.hpp>

#include <exception>
#include <vtr/core/panic.hpp>
#include <vtr/sim/search.hpp>

namespace vtr::sim {

test_bench::~test_bench() {
  // In a search the run has been looked at by now. When an exception ends the test, that is
  // what there is to tell.
  if (std::uncaught_exceptions() == 0)
    must_have_looked();
  (void)task_waits(); // frees the ends of those that did end
}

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

void test_bench::after(vtr::time::duration time, std::string_view what, detail::action act) {
  own_rule(!over_, "after() comes before run(), after which nothing happens: {}", what);
  plan(what);
  ++ahead_;
  world.after(time, [this, what = std::string(what), act = std::move(act.run)] {
    --ahead_;
    happens(what);
    act();
  });
}
void test_bench::when(std::function<bool()> is_time, std::string_view what, detail::action act) {
  own_rule(!over_, "when() comes before run(), after which nobody asks: {}", what);
  asks_from_now();
  plan(what);
  awaited_.push_back({std::move(is_time), std::string(what), std::move(act.run)});
}
void test_bench::always(std::function<bool()> holds, std::string_view rule) {
  own_rule(!over_, "always() comes before run(), after which nobody asks: {}", rule);
  asks_from_now();
  always_.push_back({std::move(holds), std::string(rule)});
}

void test_bench::asks_from_now() noexcept {
  if (!somebody_asks()) {
    looked_at_ = world.now();
    looked_after_ = loop.stats().resumed;
  }
  looked_ = false;
}
bool test_bench::somebody_asks() const noexcept {
  return !always_.empty() || std::ranges::any_of(awaited_, [](const occasion& one) {
    return static_cast<bool>(one.is_time);
  });
}
void test_bench::must_have_looked(bool at_the_end) {
  if (over_ || !somebody_asks())
    return;
  const bool went_on = looked_at_ != world.now() || looked_after_ != loop.stats().resumed;
  if (!went_on && (looked_ || !at_the_end))
    return;
  broken("run(), run_first() or try_run() turns the loop: always() and when() are asked by them "
         "alone, and the test went on without");
}

void test_bench::start(const char* who, task<void> t) {
  own_rule(!over_, "start() comes before run(), which ends every task");
  own_rule(loop.spawn(std::move(t), who), "there is memory to start a task");
  tell_panics();
}

bool test_bench::task_waits() noexcept {
  std::erase_if(left_, [](task_end* one) {
    const bool done = one->done;
    if (done)
      delete one;
    return done;
  });
  return !left_.empty();
}
void test_bench::tell_panics() noexcept {
  const char* text = nullptr;
  if (turning_)
    text = nullptr; // it comes from the program
  else if (task_waits())
    text = "try_run() left a task that has not ended. When what it uses is destroyed below it, "
           "that is why: run() ends it before, by closing().\n";
  else if (!no_task_left())
    text = "run() was still to come, so its tasks had not ended: what they hold is no leak.\n";
  detail::add_to_panics(text);
}

test_bench::task_end* test_bench::begin_task(task<void> t) {
  own_rule(!over_, "run() comes once, at the end; run_first() is for what goes before");
  must_have_looked(false);
  turning_ = true;
  tell_panics();
  // On the heap, for a task that does not end keeps it.
  auto* const hook = new task_end;
  hook->on_done = [](detached_hook* h) noexcept { static_cast<task_end*>(h)->done = true; };
  own_rule(start_detached(std::move(t), hook), "there is memory to start a task");
  return hook;
}
void test_bench::finish_task(task_end* hook) {
  if (hook->done)
    delete hook;
  else
    left_.push_back(hook);
  turning_ = false;
  tell_panics();
}

bool test_bench::after_turn() {
  ++turns_;
  looked_ = true;
  looked_at_ = world.now();
  looked_after_ = loop.stats().resumed;
  bool acted = false;
  for (std::size_t i = 0; i < awaited_.size(); ++i) // `act` may add one
    if (awaited_[i].is_time && awaited_[i].is_time()) {
      const occasion now = std::exchange(awaited_[i], {});
      fold(turns_); // much can happen at one time: each block of a write to a card
      happens(now.what);
      now.act();
      acted = true;
    }
  for (const auto& [holds, rule] : always_)
    own_rule(holds(), rule);
  return acted;
}

void test_bench::must_be_done(end how) {
  if (how == end::done)
    return;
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
  if (!no_task_left() || task_waits())
    note_line("closing() is told");
  closing_.request_cancel();
}

void test_bench::must_have_run() {
  own_rule(over_ || no_task_left(), "the test calls run(), or its tasks run on without it");
  own_rule(!task_waits(), "a task that try_run() leaves has ended when the test does: run() ends "
                          "it, by closing()");
  must_have_looked();
}

} // namespace vtr::sim

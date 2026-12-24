// What a program that uses usb::root_watcher is owed, for the tests of controllers (hosted):
// `root_watch_contract<Empty>(make, runs)` returns the first case that does not hold, or an empty
// string. `runs`: how many run()s watch the ports at a time. `Empty`: while one lives the default
// pool has no frames (refused_frames::emptied_pool).
//
// `make()` gives a new bed, owned by a smart pointer, for each case:
//   ex, world: the executor and its simulated time;
//   controller(): what root_watcher takes;
//   numbers (constexpr array): the ports that the cases plug into, one or three of them;
//   plug(which, device), unplug(which), enabled(which): port numbers[which] of the model;
//   poll(): one turn of the model and the driver, true for progress;
//   halt(): the controller stops;
//   buffer(): a lease for `scratch`;
//   turn (optional, constexpr): the time that each poll() takes, for a model that counts them.
// Every bed's ports share a bus: no two devices may be at address 0.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/root_watch.hpp>
#include <vtr/usb/testing/next_port.hpp>

namespace vtr::usb::testing {

// A device that takes `needs` to answer its request `slow_at` (from 0).
class slow_device : public named_device {
public:
  using named_device::named_device;
  time::duration needs{};
  unsigned slow_at = 0;
  std::function<time::instant()> now;

  reply control(const setup_packet& setup, std::span<const std::byte> out, bytes& in) override {
    if (needs != time::duration{} && seen == slow_at) {
      if (!asked_)
        asked_ = now();
      if (now() - *asked_ < needs)
        return reply::nak;
    }
    return named_device::control(setup, out, in);
  }
  void bus_reset() override {
    asked_.reset();
    seen = 0;
    named_device::bus_reset();
  }

private:
  std::optional<time::instant> asked_;
};

namespace detail {

using time::milliseconds;

// What a sink was told.
struct told_event {
  enum kind : std::uint8_t { connected, disconnected, let_go, failed } what;
  std::uint8_t port;
  std::uint16_t product = 0;
  io::error why{};
  time::instant when{};
};

// A watcher on a bed, with one to three devices.
template <class Bed>
struct watch_case {
  struct sink_type {
    watch_case* on;
    void connected(place at, const device& found, std::span<const std::byte> configuration) {
      on->expect(at.hub == 0, "a root port's place has no hub");
      on->expect(!configuration.empty() && configuration[1] == std::byte{descriptor::configuration},
                 "the sink gets the configuration");
      on->address[at.port] = found.address;
      on->expect(on->watcher.bus().in_use(found.address), "a device's address is in use");
      on->add(told_event::connected, at, found.descriptor.product);
    }
    task<void> disconnected(place at) {
      on->add(told_event::disconnected, at);
      if (on->linger != time::duration{})
        co_await on->bed->ex.sleep_for(on->linger);
      on->expect(on->watcher.bus().in_use(on->address[at.port]),
                 "an address is in use until disconnected() ends");
      on->add(told_event::let_go, at);
    }
    void failed(place at, io::error why) { on->add(told_event::failed, at, 0, why); }
  };
  using controller_type = std::remove_cvref_t<decltype(std::declval<Bed&>().controller())>;
  using watcher_type = root_watcher<controller_type, exec::executor, sink_type>;
  struct ended : detached_hook {
    bool done = false;
  };

  explicit watch_case(Bed& b) : bed(&b), watcher(b.controller(), b.ex, sink) {
    for (std::size_t i = 0; i < devices.size(); ++i) {
      devices[i].now = [this] { return bed->ex.now(); };
      devices[i].other_at_zero = [this, i] {
        for (std::size_t other = 0; other < devices.size(); ++other)
          if (other != i && in[other] && devices[other].address == 0 &&
              bed->enabled(static_cast<int>(other)))
            return true;
        return false;
      };
    }
  }
  ~watch_case() {
    stop.request_cancel();
    linger = {};
    go(milliseconds(2000));
  }

  void add(typename told_event::kind what, place at, std::uint16_t product = 0,
           io::error why = {}) {
    events.push_back({what, at.port, product, why, bed->ex.now()});
  }
  void expect(bool holds, const char* what) {
    if (!holds && failed.empty())
      failed = what;
  }

  void start(int runs = 1) {
    stop.reset();
    for (int i = 0; i < runs; ++i) {
      if (scratch[i].empty())
        scratch[i] = bed->buffer();
      hooks[i].done = false;
      hooks[i].on_done = [](detached_hook* h) noexcept { static_cast<ended*>(h)->done = true; };
      start_detached(watcher.run(scratch[i], stop.token()), &hooks[i]);
    }
    running = runs;
  }
  [[nodiscard]] bool all_ended() const {
    return std::all_of(hooks.begin(), hooks.begin() + running, [](auto& h) { return h.done; });
  }
  // Lets `span` go by, at most a millisecond at a time. `each` is called at each turn.
  template <class Each>
  void go(time::duration span, Each each) {
    const time::instant until = bed->ex.now() + span;
    for (int spins = 0; bed->ex.now() < until && spins < 100'000;) {
      each();
      bool progress = bed->ex.fire_timers() > 0;
      progress |= bed->ex.run_ready(64) > 0;
      progress |= bed->poll();
      if constexpr (requires { Bed::turn; }) {
        while (bed->ex.run_ready(64) > 0) {
        }
        bed->world.wait(bed->ex.now() + Bed::turn);
        continue;
      }
      if (progress && ++spins < 100'000)
        continue;
      expect(!progress, "the watcher waits between two looks");
      spins = 0;
      const time::instant next = std::min(bed->ex.next_timer(), bed->ex.now() + milliseconds(1));
      bed->world.wait(std::min(next, until));
    }
  }
  void go(time::duration span) {
    go(span, [] {});
  }
  void go(std::int64_t ms) { go(milliseconds(ms)); }

  void plug(int which) {
    in[which] = true;
    plugged_at = bed->ex.now();
    bed->plug(which, devices[which]);
  }
  void unplug(int which) {
    in[which] = false;
    bed->unplug(which);
  }

  [[nodiscard]] std::size_t count(typename told_event::kind what, int which) const {
    return static_cast<std::size_t>(std::ranges::count_if(
        events, [&](auto& e) { return e.what == what && e.port == Bed::numbers[which]; }));
  }
  [[nodiscard]] const told_event* last(int which) const {
    for (auto e = events.rbegin(); e != events.rend(); ++e)
      if (e->port == Bed::numbers[which])
        return &*e;
    return nullptr;
  }
  [[nodiscard]] bool is(int which, typename told_event::kind what) const {
    const told_event* e = last(which);
    return e != nullptr && e->what == what;
  }
  // The device on port `which` is told as connected, and is the one that is there.
  void expect_up(int which, const char* what) {
    expect(is(which, told_event::connected) && last(which)->product == devices[which].number &&
               devices[which].address != 0,
           what);
  }
  // `which` was connected at most `most` after it was plugged in last.
  void expect_within(int which, std::int64_t most, const char* what) {
    expect_up(which, what);
    expect(is(which, told_event::connected) && last(which)->when - plugged_at <= milliseconds(most),
           what);
  }
  void expect_failed(int which, io::error why, const char* what) {
    expect(is(which, told_event::failed), what);
    if (failed.empty() && last(which)->why != why)
      failed = "told as " + std::string(to_string(last(which)->why)) + ", not " +
               std::string(to_string(why));
  }

  Bed* bed;
  sink_type sink{this};
  watcher_type watcher;
  std::array<slow_device, 3> devices{slow_device(0x0a01), slow_device(0x0b02),
                                     slow_device(0x0c03)};
  std::array<bool, 3> in{};
  std::array<lease, 2> scratch;
  std::array<ended, 2> hooks;
  int running = 0;
  io::cancel_source stop;
  std::vector<told_event> events;
  std::array<std::uint8_t, 256> address{};
  time::duration linger{}; // how long the sink still uses a device that is gone
  time::instant plugged_at{};
  std::string failed;
};

// Runs `body(x)` on a new bed; what did not hold first.
template <class Make, class Body>
std::string watch_on(Make& make, const std::string& name, Body body) {
  const auto bed = make();
  watch_case<typename std::invoke_result_t<Make&>::element_type> x(*bed);
  body(x);
  unsigned collisions = 0;
  for (const auto& d : x.devices)
    collisions += d.collisions;
  x.expect(collisions == 0, one_at_zero);
  return x.failed.empty() ? std::string() : name + ": " + x.failed;
}

// Devices come, go, come again and are exchanged for one another.
template <class Case>
void come_and_go(Case& x, int runs) {
  x.start(runs);
  x.go(300);
  x.expect(x.events.empty(), "nothing is told of empty ports");
  for (int i = 0; i < static_cast<int>(x.bed->numbers.size()); ++i)
    x.plug(i);
  x.go(1500);
  for (int i = 0; i < static_cast<int>(x.bed->numbers.size()); ++i)
    x.expect_up(i, "a device is connected");
  x.unplug(0);
  x.go(300);
  x.expect(x.is(0, told_event::let_go), "a device that is pulled out is disconnected");
  x.expect(!x.watcher.bus().in_use(x.address[x.bed->numbers[0]]), "then its address is free");
  x.plug(0);
  x.go(500);
  x.expect_up(0, "a device that is plugged in again is connected again");
  // Another one, with no look between the two.
  x.unplug(0);
  x.go(5);
  x.plug(0);
  x.go(600);
  x.expect(x.count(told_event::disconnected, 0) == 2 && x.count(told_event::connected, 0) == 3,
           "an exchange between two looks is noticed");
  x.expect_up(0, "the new device is connected");
  x.go(3000);
  x.expect(x.count(told_event::connected, 0) == 3, "each device is told once");
  x.expect(x.count(told_event::failed, 0) == 0, "none fails");
}

// A device that breaks gets two tries, is told once, and gets no third until it is pulled out.
template <class Case>
void two_tries(Case& x, int runs, breaks how, unsigned at, io::error why) {
  x.devices[0].how = how;
  x.devices[0].at = at;
  x.start(runs);
  x.plug(0);
  x.go(12'000);
  x.expect_failed(0, why, "a device that breaks is told as failed");
  x.expect(x.watcher.stats().tries == 2, "it gets two tries");
  const unsigned asked = x.devices[0].seen;
  x.go(20'000);
  x.expect(x.watcher.stats().tries == 2 && x.devices[0].seen == asked, "and no third");
  x.expect(x.events.size() == 1, "it is told once");
  x.unplug(0);
  x.go(300);
  x.expect(x.events.size() == 1, "nothing is told when it is pulled out");
  x.devices[0].how = breaks::never;
  x.plug(0);
  x.go(600);
  x.expect_up(0, "plugged in again it is tried again");
}

// Two devices come at once, one is mute; then a third comes during the mute one's second try.
template <class Case>
void mute_beside(Case& x, int runs, unsigned at) {
  x.devices[0].how = breaks::silent;
  x.devices[0].at = at;
  x.start(runs);
  x.plug(0);
  x.plug(1);
  x.go(3000);
  x.expect_within(1, runs == 2 && at != 0 ? 400 : 1500, "a mute device holds up another too long");
  x.expect(x.watcher.stats().tries == 3, "the second try is on");
  x.plug(2);
  x.go(1000);
  x.expect_within(2, 400, "a second try holds up another too long");
  x.go(12'000);
  x.expect_failed(0, io::error::timed_out, "the mute device is told as failed");
}

// A second try gives way three times, and the fourth runs to its end.
template <class Case>
void gives_way(Case& x, int runs) {
  x.devices[0].how = breaks::silent;
  x.start(runs);
  x.plug(0);
  x.go(2500);
  x.plug(1);
  x.go(1000);
  x.expect_within(1, 400, "a second try gives way to a device that comes");
  x.expect(x.watcher.stats().gave_way == 1, "once");
  x.unplug(1);
  x.go(200);
  x.expect(x.is(1, told_event::let_go) && x.watcher.stats().gave_way == 2, "and to one that goes");
  x.go(800);
  x.plug(1);
  x.go(1000);
  x.expect_within(1, 400, "a second try gives way three times");
  x.unplug(1);
  x.go(300);
  x.plug(1);
  x.go(7000);
  if (runs == 1)
    x.expect(x.last(1)->when - x.plugged_at > milliseconds(3000), "and then no more");
  x.expect_within(1, 5400, "a try that gives way no more ends");
  x.expect(x.watcher.stats().gave_way == root_give_ways, "it gave way three times");
  x.expect_failed(0, io::error::timed_out, "the mute device is told as failed");
}

template <class Case>
void slow_ones(Case& x, int runs) {
  x.devices[0].needs = milliseconds(900);
  x.start(runs);
  x.plug(0);
  x.go(1500);
  x.expect_up(0, "a device that needs 900 ms is connected");
  x.expect(x.watcher.stats().tries == 1, "in its first try");
  x.unplug(0);
  x.go(300);
  x.devices[0].needs = milliseconds(3000);
  x.plug(0);
  x.go(6000);
  x.expect_up(0, "a device that needs 3 s is connected");
  x.expect(x.watcher.stats().tries == 3, "in its second try");
}

// A loose plug on one port for ever (`in` and `out` ms), beside a device that needs 3 s.
template <class Case>
void flapping(Case& x, int runs, std::int64_t in, std::int64_t out) {
  x.devices[0].needs = milliseconds(3000);
  x.start(runs);
  x.plug(0);
  for (std::int64_t gone_by = 0; gone_by < 20'000; gone_by += in + out) {
    x.plug(1);
    x.go(in);
    x.unplug(1);
    x.go(out);
  }
  x.expect_up(0, "a slow device is connected beside a loose plug");
}

// The contact breaks `at` ms after the plug, for `gap` ms.
template <class Case>
void contact_breaks(Case& x, int runs, std::int64_t at, std::int64_t gap) {
  x.start(runs);
  x.plug(0);
  x.go(at);
  x.unplug(0);
  x.go(gap);
  x.plug(0);
  x.go(1500);
  x.expect_up(0, "a device is connected after its contact broke");
  x.expect(x.count(told_event::connected, 0) == x.count(told_event::let_go, 0) + 1,
           "each connected() but the last has its disconnected()");
  x.expect(x.count(told_event::failed, 0) == 0, "one break is no failure");
}

// A device that failed is exchanged while another port's try goes on.
template <class Case>
void exchanged_beside(Case& x, int runs) {
  x.devices[0].how = breaks::stall;
  x.start(runs);
  x.plug(0);
  x.go(1000);
  x.expect(x.is(0, told_event::failed), "a device that stalls is told as failed");
  x.devices[1].how = breaks::silent;
  x.devices[1].at = 2;
  x.plug(1);
  x.go(300);
  x.unplug(0);
  x.go(150);
  x.devices[0].how = breaks::never;
  x.plug(0);
  x.go(2000);
  x.expect_up(0, "the device in its place is connected");
}

// The sink goes on using a device that is gone.
template <class Case>
void still_in_use(Case& x, int runs) {
  x.linger = milliseconds(1000);
  x.start(runs);
  x.plug(0);
  x.go(500);
  const std::uint8_t address = x.address[x.bed->numbers[0]];
  x.unplug(0);
  x.go(200);
  x.expect(x.is(0, told_event::disconnected), "the sink is told at once");
  x.plug(0);
  x.go(500);
  x.expect(x.is(0, told_event::disconnected), "its port is left alone until it lets go");
  x.expect(x.watcher.bus().in_use(address), "and its address is in use");
  x.go(1000);
  x.expect_up(0, "then the next device is connected");
}

// Every address is in use, then one is not.
template <class Case>
void no_address(Case& x, int runs) {
  struct taken {
    static task<void> all(Case& on) {
      auto& bus = on.watcher.bus();
      for (std::uint8_t a = 1; a <= max_address; ++a) {
        (void)co_await bus.hold(on.bed->ex, nullptr, 0, 0, {});
        bus.given(a);
      }
    }
  };
  start_detached(taken::all(x));
  x.start(runs);
  x.plug(0);
  x.go(3000);
  x.expect_failed(0, io::error::no_buffer_space, "with no address free a device fails");
  x.expect(x.events.size() == 1, "which is told once");
  x.expect(x.watcher.stats().tries > 3, "and tried again");
  x.watcher.bus().give_back(42);
  x.go(800);
  x.expect_up(0, "with one free it is connected");
  x.expect(x.address[x.bed->numbers[0]] == 42, "at that address");
}

// `stop` comes `at` ms after a device; then the ports are watched again.
template <class Case>
void stopped(Case& x, int runs, std::int64_t at) {
  x.start(runs);
  x.plug(0);
  x.go(at);
  const std::size_t told = x.events.size();
  x.stop.request_cancel();
  x.go(5);
  x.expect(x.all_ended(), "a stop ends run() at once");
  x.expect(x.events.size() == told, "the sink is not told of a stop");
  x.start(runs);
  x.go(1000);
  x.expect_up(0, "a later run() goes on");
  x.expect(x.count(told_event::connected, 0) == 1, "each device is told once");
}

// The controller stops `at` ms after a device has come.
template <class Case>
void halted(Case& x, int runs, std::int64_t at) {
  x.linger = milliseconds(200);
  x.start(runs);
  x.plug(0);
  x.go(at);
  x.bed->halt();
  x.go(800);
  x.expect(x.all_ended(), "run() ends when the controller has stopped");
  x.expect(x.count(told_event::connected, 0) == x.count(told_event::let_go, 0),
           "after disconnected() for each device");
  x.expect(x.count(told_event::failed, 0) == 0, "and no device is blamed");
}

// No frames from turn `at` on, for a while, with a device coming or (`going`) leaving. False
// if everything was over by then.
template <class Empty, class Case>
bool no_frames(Case& x, int runs, int at, bool going) {
  x.start(runs);
  if (going) {
    x.linger = milliseconds(100);
    x.plug(0);
    x.go(500);
    x.unplug(0);
  } else {
    x.go(150);
    x.plug(0);
  }
  x.events.clear();
  x.events.reserve(8);
  std::optional<Empty> empty;
  int turn = 0;
  bool was_over = false;
  x.go(milliseconds(600), [&] {
    if (turn++ == at) {
      was_over = !x.events.empty() && x.events.back().what != told_event::disconnected;
      empty.emplace();
    }
  });
  empty.reset();
  const bool short_of = x.watcher.stats().no_memory != 0;
  x.go(800);
  if (going) {
    x.expect(x.is(0, told_event::let_go) && x.count(told_event::let_go, 0) == 1,
             "a device that is gone is told once there is memory");
  } else {
    x.expect_up(0, "a device is connected once there is memory");
    x.expect(x.count(told_event::failed, 0) == (short_of ? 1u : 0u), "the lack is told once");
    x.expect(!short_of || x.events.front().why == io::error::no_buffer_space, "as what it is");
  }
  x.expect(!x.all_ended(), "run() goes on");
  x.expect(turn > at, "a turn without frames");
  return !was_over;
}

} // namespace detail

template <class Empty, class Make>
std::string root_watch_contract(Make make, int runs) {
  using bed_type = typename std::invoke_result_t<Make&>::element_type;
  std::string failed;
  const auto on = [&](const std::string& name, auto body) {
    if (failed.empty())
      failed = detail::watch_on(make, name, body);
  };
  on("come and go", [&](auto& x) { detail::come_and_go(x, runs); });
  for (const unsigned at : {0u, 2u})
    on("mute from request " + std::to_string(at), [&](auto& x) {
      detail::two_tries(x, runs, breaks::silent, at, io::error::timed_out);
    });
  on("a stall", [&](auto& x) {
    detail::two_tries(x, runs, breaks::stall, 2, io::error::unsupported);
  });
  on("an error", [&](auto& x) {
    detail::two_tries(x, runs, breaks::error, 3, io::error::io_failure);
  });
  on("slow devices", [&](auto& x) { detail::slow_ones(x, runs); });
  for (std::int64_t at = 0; at <= 260; at += 10)
    for (const std::int64_t gap : {5, 120})
      on("a contact broken for " + std::to_string(gap) + " ms at " + std::to_string(at),
         [&](auto& x) { detail::contact_breaks(x, runs, at, gap); });
  on("a device still in use", [&](auto& x) { detail::still_in_use(x, runs); });
  on("no address free", [&](auto& x) { detail::no_address(x, runs); });
  for (std::int64_t at = 0; at <= 260; at += 10) {
    on("a stop at " + std::to_string(at), [&](auto& x) { detail::stopped(x, runs, at); });
    on("a halt at " + std::to_string(at), [&](auto& x) { detail::halted(x, runs, at); });
  }
  for (const bool going : {false, true}) {
    constexpr int apart = requires { bed_type::turn; } ? 7 : 1; // such a bed has many turns
    bool reached = true;
    int at = 0;
    for (; reached && failed.empty(); at += apart)
      on("no frames from turn " + std::to_string(at) + (going ? " of a loss" : " of a try"),
         [&](auto& x) { reached = detail::no_frames<Empty>(x, runs, at, going); });
    if (failed.empty() && at < 50)
      failed = "too few turns without frames";
  }
  if constexpr (bed_type::numbers.size() > 1) {
    for (const unsigned at : {0u, 2u})
      on("beside one mute from request " + std::to_string(at),
         [&](auto& x) { detail::mute_beside(x, runs, at); });
    on("giving way", [&](auto& x) { detail::gives_way(x, runs); });
    for (const auto& [in, out] : {std::pair{250, 150}, std::pair{130, 30}, std::pair{1000, 200}})
      on("beside a loose plug, " + std::to_string(in) + " ms in",
         [&](auto& x) { detail::flapping(x, runs, in, out); });
    on("exchanged beside a try", [&](auto& x) { detail::exchanged_beside(x, runs); });
  }
  return failed;
}

} // namespace vtr::usb::testing

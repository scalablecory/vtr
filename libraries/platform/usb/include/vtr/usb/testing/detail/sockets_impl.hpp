// The bodies of ../sockets.hpp's functions, and its cases. Their declarations and contracts are in
// that header, which includes this file at its end.
#pragma once

#include <algorithm>
#include <vtr/usb/testing/sockets.hpp> // IWYU pragma: keep

namespace vtr::usb::testing {

namespace detail {

template <class Bed>
socket_case<Bed>::socket_case(Bed& b)
    : bed(&b),
      disk(b.controller(), b.ex, choice{[](auto&, socket) -> task<bool> { co_return true; }}),
      usb(b.controller(), b.ex, b.pool, pick, tell, disk) {
  events.reserve(64);
  for (auto& net : nets)
    net.now = [this] { return bed->ex.now(); };
}

template <class Bed>
socket_case<Bed>::~socket_case() {
  stop.request_cancel();
  pick.linger = {};
  go(8000);
}

template <class Bed>
void socket_case<Bed>::expect(bool holds, const std::string& what) {
  if (!holds && failed.empty())
    failed = what;
}

template <class Bed>
void socket_case<Bed>::beside(task<void> work, ended& hook) {
  hook.done = false;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<ended*>(h)->done = true; };
  hook.on_failure = [](detached_hook* h, std::exception_ptr why) noexcept {
    static_cast<ended*>(h)->why = why;
  };
  start_detached(std::move(work), &hook);
}

template <class Bed>
void socket_case<Bed>::start() {
  beside(usb.run(stop.token()), run_hook);
}

template <class Bed>
template <class Each>
void socket_case<Bed>::go(time::duration span, Each each) {
  const time::instant until = bed->ex.now() + span;
  for (int spins = 0; bed->ex.now() < until && spins < 100'000;) {
    each();
    bed->ex.fire_timers(); // as exec::turn, without which this library can be used
    bed->ex.run_ready(64);
    const bool progress = bed->poll() || bed->ex.has_ready();
    if constexpr (requires { Bed::turn; }) {
      while (bed->ex.has_ready())
        bed->ex.run_ready(64);
      bed->world.wait(bed->ex.now() + Bed::turn);
      continue;
    }
    if (progress && ++spins < 100'000)
      continue;
    expect(!progress, "the sockets wait between two looks");
    spins = 0;
    const time::instant next =
        std::min(bed->ex.next_timer(), bed->ex.now() + time::milliseconds(1));
    bed->world.wait(std::min(next, until));
  }
}

template <class Bed>
std::size_t socket_case<Bed>::count(typename socket_event::kind what, socket at) const {
  return static_cast<std::size_t>(std::ranges::count_if(
      events, [&](const socket_event& e) { return e.what == what && e.at == at; }));
}

template <class Bed>
const socket_event* socket_case<Bed>::last(socket at) const {
  for (auto e = events.rbegin(); e != events.rend(); ++e)
    if (e->at == at)
      return &*e;
  return nullptr;
}

template <class Bed>
bool socket_case<Bed>::is(socket at, typename socket_event::kind what) const {
  const socket_event* e = last(at);
  return e != nullptr && e->what == what;
}

template <class Make, class Body>
std::string sockets_on(Make& make, const std::string& name, Body body) {
  const auto bed = make();
  const std::size_t buffers = bed->pool.available();
  std::string failed;
  {
    socket_case<typename std::invoke_result_t<Make&>::element_type> x(*bed);
    body(x);
    x.stop.request_cancel();
    x.pick.linger = {};
    x.go(8000);
    x.expect(x.run_hook.done, "run() ends after a stop");
    x.expect(x.usb.hubs() == 0, "and no hub's task is left");
    x.expect(bed->pool.available() == buffers, "and each buffer is back");
    failed = x.failed;
    if (!failed.empty())
      for (const socket_event& e : x.events) {
        failed += e.what == socket_event::came   ? "\n  came: "
                  : e.what == socket_event::left ? "\n  left: "
                                                 : "\n  failed: ";
        failed += text(e.at).c_str();
        if (e.what == socket_event::came)
          failed += ", " + e.name;
        if (e.what == socket_event::failed)
          failed += ", " + std::string(to_string(e.why));
        failed += ", at " + std::to_string(e.when.ns / 1'000'000) + " ms";
      }
  }
  return failed.empty() ? failed : name + ": " + failed;
}

// --- the cases ------------------------------------------------------------------------------

using event = socket_event;

// Two hubs in a row with a device on each, which come, go in part, and come again.
template <class Case>
void hubs_in_a_row(Case& x) {
  x.put(x.hub, 1, &x.nets[0]);
  x.put(x.hub, 3, &x.inner);
  x.put(x.inner, 2, &x.nets[1]);
  x.pick.wants = true;
  x.pick.linger = time::milliseconds(300);
  x.start();
  x.bed->plug(0, x.hub);
  x.go(3000);
  x.expect(x.events.size() == 4, "each device is told once");
  x.expect(x.is(x.in(), event::came) && x.last(x.in())->name == "a hub", "the hub");
  x.expect(x.is(x.in(1), event::came), "the device on it");
  x.expect(x.is(x.in(3), event::came) && x.last(x.in(3))->name == "a hub", "the second hub");
  x.expect(x.is(x.in(3, 2), event::came), "the device on that");
  x.expect(x.usb.hubs() == 2, "each hub has its task");
  x.expect(x.pick.has.has_value() && x.pick.offers == 2 + 2, "the first one gets each device");
  const std::array addresses{x.hub.address, x.inner.address, x.nets[0].address, x.nets[1].address};
  for (std::size_t i = 0; i < addresses.size(); ++i)
    for (std::size_t k = 0; k < i; ++k)
      x.expect(addresses[i] != 0 && addresses[i] != addresses[k], "no two have one address");
  const std::uint8_t kept = x.nets[0].address;
  // The second hub goes, and what is behind it before it.
  x.hub.unplug(3);
  x.go(2500);
  x.expect(x.events.size() == 6 && x.events[4].at == x.in(3, 2) && x.events[5].at == x.in(3) &&
               x.events[4].what == event::left && x.events[5].what == event::left,
           "a hub's devices are gone before it");
  x.expect(x.usb.hubs() == 1, "its task has ended");
  x.expect(x.nets[0].address == kept && x.is(x.in(1), event::came), "the others stay");
  x.expect(!x.usb.bus().in_use(addresses[1]) && !x.usb.bus().in_use(addresses[3]),
           "their addresses are free");
  x.put(x.hub, 3, &x.inner);
  x.go(2500);
  x.expect(x.is(x.in(3), event::came) && x.is(x.in(3, 2), event::came), "they come again");
  // All of it goes at once.
  x.bed->unplug(0);
  x.go(4000);
  for (const auto at : {x.in(), x.in(1), x.in(3), x.in(3, 2)})
    x.expect(x.is(at, event::left), "all are gone with the first hub");
  x.expect(x.events.back().at == x.in(), "which is the last");
  x.expect(!x.pick.has && x.usb.hubs() == 0, "and nobody has anything");
  x.expect(x.count(event::failed, x.in()) + x.count(event::failed, x.in(3)) == 0,
           "a hub that is pulled out is no failure");
}

// What nobody took is offered again when a taker lets go, and when it wishes so.
template <class Case>
void offered_again(Case& x) {
  x.put(x.hub, 1, &x.nets[0]);
  x.put(x.hub, 2, &x.nets[1]);
  x.start();
  x.bed->plug(0, x.hub);
  x.go(2000);
  x.expect(x.pick.offers == 3 && !x.pick.has, "the hub and both devices were offered");
  x.go(1000);
  x.expect(x.pick.offers == 3, "and not again for nothing");
  x.pick.wants = x.pick.wishes = true;
  x.go(500);
  x.expect(x.pick.has.has_value() && x.pick.offers == 5, "at a wish both are, and one is taken");
  const socket first = *x.pick.has;
  x.go(500);
  x.expect(x.pick.offers == 5, "once");
  x.hub.unplug(first.way[1]);
  x.go(1000);
  const socket second = first == x.in(1) ? x.in(2) : x.in(1);
  x.expect(x.pick.has == second, "when it is gone, the other one is offered again");
  x.expect(x.events.size() == 4, "of which only the going is told");
  x.go(500);
  x.expect(!x.nets[0].configuration && !x.nets[1].configuration, "no offer configures a device");
}

// A taker has the socket `at` reset, several times: its device goes and comes, and no other does.
// The sockets are the controller's, a hub's and the second hub's.
template <class Case>
void socket_reset(Case& x, socket at) {
  x.pick.wants = true;
  if (at.depth() == 1) {
    x.start();
    x.bed->plug(0, x.nets[0]);
  } else {
    x.put(x.hub, 3, &x.inner);
    x.put(x.hub, 2, &x.nets[1]);
    x.put(at.depth() == 2 ? x.hub : x.inner, at.way[at.depth() - 1], &x.nets[0]);
    x.pick.only = x.nets[0].number;
    x.start();
    x.bed->plug(0, x.hub);
  }
  x.go(5000);
  x.expect(x.pick.has == at, "it is taken");
  x.pick.linger = time::milliseconds(300); // it takes its time to let go
  for (unsigned round = 1; round <= 3; ++round) {
    x.pick.wishes_reset = true;
    x.go(3000);
    x.expect(x.pick.has == at, "it is taken again");
    x.expect(x.count(event::left, at) == round && x.count(event::came, at) == round + 1,
             "having gone and come, once for each wish");
  }
  x.go(1000);
  x.expect(x.count(event::left, at) == 3, "and not again for nothing");
  std::size_t gone = 0;
  for (const auto& e : x.events)
    gone += e.what == event::left;
  x.expect(gone == 3, "and nobody else has gone");
}

// A taker wishes for a reset without a device, and while its hub is pulled out.
template <class Case>
void socket_reset_of_none(Case& x) {
  x.pick.wants = x.pick.wishes_reset = true;
  x.put(x.hub, 1, &x.nets[0]);
  x.start();
  x.go(500);
  x.expect(x.events.empty(), "without a device nothing is reset");
  for (std::int64_t later = 0; later < 300; later += 20) {
    x.bed->plug(0, x.hub);
    x.go(2500);
    x.expect(x.pick.has == x.in(1), "it is taken");
    x.pick.wishes_reset = true;
    x.go(later);
    x.bed->unplug(0);
    x.go(2000);
    x.expect(!x.pick.has && x.usb.hubs() == 0, "and gone with its hub");
  }
}

// A mute device on a hub, and its neighbour, which comes with it.
template <class Case>
void mute_neighbour(Case& x, unsigned at) {
  x.nets[0].how = breaks::silent;
  x.nets[0].at = at;
  x.start();
  x.bed->plug(0, x.hub);
  x.go(1500);
  const time::instant begin = x.bed->ex.now();
  x.put(x.hub, 1, &x.nets[0]);
  x.put(x.hub, 2, &x.nets[1]);
  x.go(12000);
  x.expect(x.is(x.in(1), event::failed) && x.last(x.in(1))->why == io::error::timed_out,
           "the mute device is told as such");
  x.expect(x.count(event::failed, x.in(1)) == 1, "once");
  x.expect(x.is(x.in(2), event::came), "its neighbour is connected");
  if (x.failed.empty())
    x.expect(x.last(x.in(2))->when - begin <= time::milliseconds(7500), "after its two tries");
  x.hub.unplug(1);
  x.go(500);
  x.nets[0].how = breaks::never;
  x.put(x.hub, 1, &x.nets[0]);
  x.go(1500);
  x.expect(x.is(x.in(1), event::came), "the next one in its socket is tried");
  x.expect(x.count(event::left, x.in(1)) == 0, "a device that never came does not leave");
}

// A hub that breaks at its request `at` works all the same or is told as failed, once; the next one
// in its socket works. False if it got no such request.
template <class Case>
bool breaking_hub(Case& x, breaks how, unsigned at) {
  x.put(x.inner, 1, &x.nets[1]);
  x.put(x.hub, 2, &x.nets[0]);
  x.start();
  x.bed->plug(0, x.hub);
  x.go(1500);
  x.inner.how = how;
  x.inner.at = at;
  x.inner.seen = 0;
  x.put(x.hub, 3, &x.inner);
  x.go(20000);
  const bool reached = x.inner.seen > at;
  const bool works = x.is(x.in(3, 1), event::came);
  const std::size_t told = x.count(event::failed, x.in(3));
  // One that goes mute once it has started is asked on, for good.
  const bool asked_on = how == breaks::silent && x.inner.port_[4].powered;
  x.expect(works ? told == 0 : (told == 1 || asked_on), "a hub works, or is told as failed, once");
  x.expect(how != breaks::silent || !works || !reached, "a mute one does not work");
  x.hub.unplug(3);
  x.go(12000);
  x.expect(!x.is(x.in(3), event::came) && !x.is(x.in(3, 1), event::came), "then it is gone");
  x.inner.how = breaks::never;
  x.put(x.hub, 3, &x.inner);
  x.go(3000);
  x.expect(x.is(x.in(3, 1), event::came), "the next hub in the socket works");
  x.expect(x.is(x.in(2), event::came) && x.count(event::came, x.in(2)) == 1,
           "the first hub's own device stays");
  return reached;
}

// The hub answers no more, and nobody says that it was pulled out.
template <class Case>
void lost_hub(Case& x) {
  x.put(x.hub, 3, &x.inner);
  x.put(x.inner, 1, &x.nets[0]);
  x.pick.wants = true;
  x.start();
  x.bed->plug(0, x.hub);
  x.go(3000);
  x.expect(x.pick.has == x.in(3, 1), "a device behind two hubs is taken");
  x.hub.port_[3].child = nullptr; // with no change to be read
  x.go(9000);
  if (x.count(event::failed, x.in(3)) == 0)
    return; // a controller that does not tell a hub that is gone from one that is silent
  x.expect(x.is(x.in(3, 1), event::left) && !x.pick.has, "what was behind it is told as gone");
  x.expect(x.usb.hubs() == 1, "and its task has ended");
  x.hub.unplug(3);
  x.go(2000);
  x.expect(x.is(x.in(3), event::left), "then it is pulled out");
  x.put(x.hub, 3, &x.inner);
  x.go(2500);
  x.expect(x.pick.has == x.in(3, 1), "and works when it comes again");
}

// No frames from turn `at` on, for a while, beside what the hub does. False if all was over.
template <class Empty, class Case>
bool sockets_without_frames(Case& x, int at, bool going) {
  x.put(x.hub, 1, &x.nets[0]);
  x.put(x.hub, 3, &x.inner);
  x.put(x.inner, 2, &x.nets[1]);
  x.pick.wants = going;
  x.start();
  if (going) {
    x.bed->plug(0, x.hub);
    x.go(3000);
    x.expect(x.events.size() == 4, "all are there");
    x.hub.unplug(3);
  } else {
    x.go(150);
    x.bed->plug(0, x.hub);
  }
  const std::size_t due = going ? 6 : 4;
  std::optional<Empty> empty;
  int turn = 0;
  bool was_over = false;
  x.go(time::milliseconds(2600), [&] {
    if (turn == at) {
      was_over = x.events.size() == due;
      empty.emplace();
    }
    if (empty && turn == at + 600)
      empty.reset();
    ++turn;
  });
  empty.reset();
  x.go(3500);
  x.expect(!x.run_hook.done, "run() goes on");
  if (going) {
    x.expect(x.is(x.in(3, 2), event::left) && x.is(x.in(3), event::left), "they are gone");
    x.expect(x.count(event::left, x.in(3, 2)) == 1, "which is told once");
  } else {
    for (const auto where : {x.in(), x.in(1), x.in(3), x.in(3, 2)}) {
      x.expect(x.count(event::came, where) == 1 && x.count(event::left, where) == 0,
               "once there is memory each device is there, and told once");
      x.expect(x.count(event::failed, where) <= 1, "and so is the lack");
    }
    for (const event& e : x.events)
      x.expect(e.what != event::failed || e.why == io::error::no_buffer_space, "as what it is");
  }
  x.expect(turn > at, "a turn without frames");
  return !was_over;
}

// `stop`, or the end of the controller, `at` ms after a hub has come with everything on it.
template <class Case>
void sockets_stopped(Case& x, std::int64_t at, bool halts) {
  x.put(x.hub, 1, &x.nets[0]);
  x.put(x.hub, 3, &x.inner);
  x.put(x.inner, 2, &x.nets[1]);
  x.pick.wants = true;
  x.start();
  x.bed->plug(0, x.hub);
  x.go(at);
  const std::size_t told = x.events.size();
  if (halts)
    x.bed->halt();
  else
    x.stop.request_cancel();
  x.go(4000);
  x.expect(x.run_hook.done && !x.run_hook.why, "run() ends");
  x.expect(x.usb.hubs() == 0, "with the hubs' tasks");
  if (!halts) {
    x.expect(x.events.size() == told, "nobody is told of a stop");
    return;
  }
  x.expect(!x.pick.has, "the devices of a controller that has stopped are gone");
  for (const auto where : {x.in(), x.in(1), x.in(3), x.in(3, 2)})
    x.expect(!x.is(where, event::came), "and told as gone");
}

// What a taker throws ends all, and comes out of run().
template <class Case>
void taker_throws(Case& x, socket at) {
  x.put(x.hub, 1, &x.nets[0]);
  x.put(x.hub, 3, &x.inner);
  x.put(x.inner, 2, &x.nets[1]);
  x.throws_at = at;
  x.start();
  x.bed->plug(0, x.hub);
  x.go(6000);
  bool its_own = false;
  try {
    if (x.run_hook.why)
      std::rethrow_exception(x.run_hook.why);
  } catch (const vtr::state_conflict& e) {
    its_own = e.is(errc::exists);
  }
  x.run_hook.why = nullptr;
  x.expect(x.run_hook.done && its_own, "what a taker throws comes out of run()");
  x.expect(x.usb.hubs() == 0, "and the hubs' tasks have ended");
}

// Every address is in use when a hub and its device come; then some are not.
template <class Case>
void sockets_without_address(Case& x) {
  struct taken {
    static task<void> all_but(Case& on, std::uint8_t least) {
      auto& bus = on.usb.bus();
      for (std::uint8_t a = least; a <= max_address; ++a) {
        (void)co_await bus.hold(on.bed->ex, nullptr, 0, 0, {});
        bus.given(a);
      }
    }
  };
  start_detached(taken::all_but(x, 2)); // one is left, for the hub
  x.put(x.hub, 1, &x.nets[0]);
  x.put(x.hub, 2, &x.nets[1]);
  x.start();
  x.bed->plug(0, x.hub);
  x.go(4000);
  for (const auto at : {x.in(1), x.in(2)}) {
    x.expect(x.is(at, event::failed) && x.last(at)->why == io::error::no_buffer_space,
             "with no address free a device fails");
    x.expect(x.count(event::failed, at) == 1, "which is told once");
  }
  x.usb.bus().give_back(42);
  x.go(1500);
  x.expect(x.is(x.in(1), event::came) != x.is(x.in(2), event::came), "with one free one comes");
  x.usb.bus().give_back(43);
  x.go(1500);
  x.expect(x.is(x.in(1), event::came) && x.is(x.in(2), event::came), "and then the other");
}

// Reads blocks of the stick until one fails; what it failed with.
template <class Case>
task<void> read_on(Case& x, std::optional<io::error>& out_end, time::instant& out_when) {
  for (;;) {
    auto buffer = x.bed->buffer();
    try {
      const auto got = co_await x.disk.read_blocks(0, 1, std::move(buffer));
      if (!got.status)
        out_end = got.status.error();
    } catch (const vtr::io_failure& e) {
      out_end = e.code();
    }
    if (out_end)
      break;
    co_await x.bed->ex.sleep_for(time::milliseconds(3));
  }
  out_when = x.bed->ex.now();
}

template <class Case>
task<void> find(Case& x, io::result<void>& out) {
  out = co_await x.disk.find_medium();
}
// find_medium()'s answer, `ms` later at the latest.
template <class Case>
io::result<void> find_now(Case& x, std::int64_t ms = 1500) {
  io::result<void> found = std::unexpected(io::error::closed);
  typename Case::ended hook;
  x.beside(find(x, found), hook);
  for (std::int64_t t = 0; t < ms && !hook.done; t += 10)
    x.go(10);
  x.expect(hook.done, "find_medium() ends");
  if (hook.why)
    std::rethrow_exception(std::exchange(hook.why, nullptr));
  return found;
}

// A stick at work behind two hubs, one of which is pulled out; then the next stick.
template <class Case>
void stick_at_work(Case& x, bool whole) {
  x.put(x.hub, 3, &x.inner);
  x.put(x.inner, 2, &x.one);
  x.start();
  x.expect(find_now(x, 10).error_or(io::error{}) == io::error::not_connected, "no stick yet");
  x.bed->plug(0, x.hub);
  x.go(3000);
  x.expect(x.disk.plugged() && x.disk.at() == x.in(3, 2), "the stick is plugged in");
  x.expect(x.one.commands.empty() && x.one.configuration == 0, "and was asked nothing");
  x.expect(find_now(x).has_value(), "it is found");
  std::optional<io::error> end;
  time::instant when{};
  typename Case::ended hook;
  x.beside(read_on(x, end, when), hook);
  x.go(200);
  x.expect(!end, "it can be read");
  const time::instant pulled = x.bed->ex.now();
  if (whole)
    x.bed->unplug(0);
  else
    x.hub.unplug(3);
  x.go(8000);
  x.expect(end == io::error::not_connected, "a read ends with not_connected");
  x.expect(when - pulled <= time::milliseconds(1000), "within a second");
  x.expect(hook.done && !x.disk.plugged(), "and the stick is gone");
  x.expect(find_now(x, 10).error_or(io::error{}) == io::error::not_connected, "for find_medium()");
  x.inner.unplug(2);
  x.put(x.inner, 4, &x.two);
  if (whole)
    x.bed->plug(0, x.hub);
  else
    x.put(x.hub, 3, &x.inner);
  x.go(3000);
  x.expect(x.disk.at() == x.in(3, 4) && find_now(x).has_value(), "the next one is another medium");
}

// Two sticks: the first is used until it is pulled out, then the second.
template <class Case>
void two_sticks(Case& x) {
  x.put(x.hub, 1, &x.one);
  x.put(x.hub, 2, &x.two);
  x.start();
  x.bed->plug(0, x.hub);
  x.go(2000);
  x.expect(x.disk.at() == x.in(1) && find_now(x).has_value(), "the first one that came");
  x.hub.unplug(1);
  x.go(1000);
  x.expect(x.disk.at() == x.in(2) && x.disk.plugged(), "then the other one");
  x.expect(x.two.commands.empty(), "which is asked nothing yet");
  std::optional<io::error> end;
  time::instant when{};
  typename Case::ended hook;
  x.beside(read_on(x, end, when), hook);
  x.go(50);
  x.expect(end == io::error::not_connected, "a request before find_medium() fails");
  x.expect(find_now(x).has_value(), "it is found");
}

// `wanted` turns the first stick down, with a throw or without, and takes the second.
template <class Case, class Disk>
task<bool> not_the_first(Case& x, Disk& disk, socket at, bool throws) {
  auto buffer = x.bed->buffer();
  const auto got = co_await disk.read_blocks(0, 1, std::move(buffer));
  x.expect(got.status.has_value(), "`wanted` can read the stick");
  if (at == x.in(1) && throws)
    vtr::raise<vtr::state_conflict>(errc::exists);
  co_return at != x.in(1);
}
template <class Case>
void unwanted_stick(Case& x, bool throws) {
  unsigned asked = 0;
  x.disk.wanted().ask = [&](auto& disk, socket at) {
    ++asked;
    return not_the_first(x, disk, at, throws);
  };
  x.put(x.hub, 1, &x.one);
  x.start();
  x.bed->plug(0, x.hub);
  x.go(2000);
  bool thrown = false;
  try {
    x.expect(find_now(x).error_or(io::error{}) == io::error::not_connected && !throws,
             "with that one alone there is no stick");
  } catch (const vtr::state_conflict&) {
    thrown = true;
  }
  x.expect(thrown == throws, "what `wanted` throws comes out");
  x.expect(find_now(x).error_or(io::error{}) == io::error::not_connected && asked == 1,
           "it is asked once for each stick");
  x.put(x.hub, 2, &x.two);
  x.go(1000);
  x.expect(x.disk.at() == x.in(2) && find_now(x).has_value() && asked == 2, "the second is it");
  // Pulled out and plugged in again, the first is new; the second is in use.
  x.hub.unplug(1);
  x.go(500);
  x.put(x.hub, 1, &x.one);
  x.go(1000);
  x.expect(x.disk.at() == x.in(2) && x.disk.plugged(), "the second one stays");
  x.hub.unplug(2);
  x.go(1000);
  x.expect(x.disk.at() == x.in(1) && x.disk.plugged(), "then the first is offered again");
}

// Both are there from the start: find_medium() goes from the one to the other by itself.
template <class Case>
void unwanted_then_wanted(Case& x) {
  x.disk.wanted().ask = [&](auto& disk, socket at) { return not_the_first(x, disk, at, false); };
  x.put(x.hub, 1, &x.one);
  x.put(x.hub, 2, &x.two);
  x.start();
  x.bed->plug(0, x.hub);
  x.go(2000);
  x.expect(x.disk.at() == x.in(1), "the first came first");
  x.expect(find_now(x).has_value() && x.disk.at() == x.in(2), "one call finds the other");
  x.disk.give_up();
  x.expect(!x.disk.plugged(), "given up");
  x.expect(find_now(x).error_or(io::error{}) == io::error::not_connected,
           "neither is offered again");
}

// The stick is pulled out while `wanted` reads it.
template <class Case, class Disk>
task<bool> read_until_it_fails(Case& x, Disk& disk, bool& out_failed) {
  for (;;) {
    auto buffer = x.bed->buffer();
    try {
      (void)co_await disk.read_blocks(0, 1, std::move(buffer));
    } catch (const vtr::io_failure&) {
      out_failed = true;
      throw;
    }
    co_await x.bed->ex.sleep_for(time::milliseconds(5));
  }
}
template <class Case>
void pulled_while_asked(Case& x) {
  bool failed = false;
  x.disk.wanted().ask = [&](auto& disk, socket) { return read_until_it_fails(x, disk, failed); };
  x.put(x.hub, 1, &x.one);
  x.start();
  x.bed->plug(0, x.hub);
  x.go(2000);
  io::result<void> found{};
  typename Case::ended hook;
  x.beside(find(x, found), hook);
  x.go(200);
  x.expect(!hook.done, "`wanted` reads");
  x.hub.unplug(1);
  x.go(3000);
  x.expect(hook.done && failed && hook.why == nullptr &&
               found.error_or(io::error{}) == io::error::not_connected,
           "a stick that is pulled out meanwhile is no stick, though the read failed first");
  hook.why = nullptr;
  x.expect(!x.disk.plugged() && x.is(x.in(1), event::left), "and is gone");
}

// The parts of the contract (sockets_part). `on(name, body)` runs a case.
template <class Bed>
void devices_part(auto& on) {
  on("hubs in a row", [](auto& x) { detail::hubs_in_a_row(x); });
  on("offered again", [](auto& x) { detail::offered_again(x); });
  using bed_case = detail::socket_case<Bed>;
  for (const socket at : {bed_case::in(), bed_case::in(1), bed_case::in(3, 2)})
    on(std::string("a reset of ") + text(at).c_str(),
       [&](auto& x) { detail::socket_reset(x, at); });
  on("a reset of nobody's socket", [](auto& x) { detail::socket_reset_of_none(x); });
  for (const unsigned at : {0u, 2u})
    on("a neighbour mute from request " + std::to_string(at),
       [&](auto& x) { detail::mute_neighbour(x, at); });
  on("a lost hub", [](auto& x) { detail::lost_hub(x); });
  on("no address free", [](auto& x) { detail::sockets_without_address(x); });
  for (const bool whole : {false, true})
    on(whole ? "a stick, and all pulled out" : "a stick, and its hub pulled out",
       [&](auto& x) { detail::stick_at_work(x, whole); });
  on("two sticks", [](auto& x) { detail::two_sticks(x); });
  for (const bool throws : {false, true})
    on(throws ? "a stick on which `wanted` throws" : "a stick that is not wanted",
       [&](auto& x) { detail::unwanted_stick(x, throws); });
  on("the wrong stick beside the right one", [](auto& x) { detail::unwanted_then_wanted(x); });
  on("a stick pulled out while it is asked", [](auto& x) { detail::pulled_while_asked(x); });
  for (const socket at : {bed_case::in(), bed_case::in(1), bed_case::in(3, 2)})
    on(std::string("a throw at ") + text(at).c_str(),
       [&](auto& x) { detail::taker_throws(x, at); });
}

void broken_hub_part(auto& on, int coarse) {
  for (const breaks how : {breaks::stall, breaks::error, breaks::silent, breaks::lost_answer}) {
    bool reached = true;
    for (unsigned at = 0; at < 14 && reached; at += coarse == 1 ? 1 : 3)
      on("a hub that breaks (" + std::to_string(static_cast<int>(how)) + ") at request " +
             std::to_string(at),
         [&](auto& x) { reached = detail::breaking_hub(x, how, at); });
  }
}

void stop_part(auto& on, int coarse) {
  for (std::int64_t at = 0; at <= 1500; at += 30 * coarse) {
    on("a stop at " + std::to_string(at), [&](auto& x) { detail::sockets_stopped(x, at, false); });
    on("a halt at " + std::to_string(at), [&](auto& x) { detail::sockets_stopped(x, at, true); });
  }
}

template <class Empty>
void no_frames_part(auto& on, int coarse, std::string& failed) {
  for (const bool going : {false, true}) {
    bool reached = true;
    int at = 0;
    // A third of the time without frames at most, so that each task meets it.
    for (; reached && failed.empty(); at += coarse == 1 ? 7 : 200)
      on("no frames from turn " + std::to_string(at) + (going ? " of a loss" : " of a hub"),
         [&](auto& x) { reached = detail::sockets_without_frames<Empty>(x, at, going); });
    if (failed.empty() && at < 50)
      failed = "too few turns without frames";
  }
}

} // namespace detail

template <class Empty, class Make>
std::string sockets_contract(Make make, sockets_part part) {
  using bed_type = typename std::invoke_result_t<Make&>::element_type;
  constexpr int coarse = requires { bed_type::turn; } ? 7 : 1; // such a bed has many turns
  std::string failed;
  const auto on = [&](const std::string& name, auto body) {
    if (failed.empty())
      failed = detail::sockets_on(make, name, body);
  };
  const auto runs = [part](sockets_part one) { return part == sockets_part::all || part == one; };
  if (runs(sockets_part::devices))
    detail::devices_part<bed_type>(on);
  if (runs(sockets_part::broken_hub))
    detail::broken_hub_part(on, coarse);
  if (runs(sockets_part::stop))
    detail::stop_part(on, coarse);
  if (runs(sockets_part::no_frames))
    detail::no_frames_part<Empty>(on, coarse, failed);
  return failed;
}

} // namespace vtr::usb::testing

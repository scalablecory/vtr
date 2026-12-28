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
//   turn (optional, constexpr): the time that a poll() with progress takes, for a model that
//     counts them. One without takes as long as nothing is due, at most a millisecond.
// Every bed's ports share a bus: no two devices may be at address 0.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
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
    void connected(place at, const device& found, std::span<const std::byte> configuration);
    task<void> disconnected(place at);
    void failed(place at, io::error why) { on->add(told_event::failed, at, 0, why); }
  };
  using controller_type = std::remove_cvref_t<decltype(std::declval<Bed&>().controller())>;
  using watcher_type = root_watcher<controller_type, decltype(Bed::ex), sink_type>;
  struct ended : detached_hook {
    bool done = false;
  };

  explicit watch_case(Bed& b);
  ~watch_case();

  void add(typename told_event::kind what, place at, std::uint16_t product = 0, io::error why = {});
  void expect(bool holds, const char* what);

  void start(int runs = 1);
  // Stops every run(), and lets time go by until they ended, for at most 2 s. False: one did not.
  bool end();
  [[nodiscard]] bool all_ended() const;
  // Lets `span` go by, at most a millisecond at a time. `each` is called at each turn.
  template <class Each>
  void go(time::duration span, Each each);
  void go(time::duration span);
  void go(std::int64_t ms) { go(milliseconds(ms)); }

  void plug(int which);
  void unplug(int which);

  [[nodiscard]] std::size_t count(typename told_event::kind what, int which) const;
  [[nodiscard]] const told_event* last(int which) const;
  [[nodiscard]] bool is(int which, typename told_event::kind what) const;
  // The device on port `which` is told as connected, and is the one that is there.
  void expect_up(int which, const char* what);
  // `which` was connected at most `most` after it was plugged in last.
  void expect_within(int which, std::int64_t most, const char* what);
  void expect_failed(int which, io::error why, const char* what);

  Bed* bed;
  sink_type sink{this};
  watcher_type watcher;
  std::array<slow_device, 3> devices{slow_device(0x0a01), slow_device(0x0b02), slow_device(0x0c03)};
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
std::string watch_on(Make& make, const std::string& name, Body body);

// Devices come, go, come again and are exchanged for one another.
template <class Case>
void come_and_go(Case& x, int runs);

// A device that breaks gets two tries, is told once, and gets no third until it is pulled out.
template <class Case>
void two_tries(Case& x, int runs, breaks how, unsigned at, io::error why);

// Two devices come at once, one is mute; then a third comes during the mute one's second try.
template <class Case>
void mute_beside(Case& x, int runs, unsigned at);

// A second try gives way three times, and the fourth runs to its end.
template <class Case>
void gives_way(Case& x, int runs);

template <class Case>
void slow_ones(Case& x, int runs);

// A loose plug on one port for ever (`in` and `out` ms), beside a device that needs 3 s.
template <class Case>
void flapping(Case& x, int runs, std::int64_t in, std::int64_t out);

// The contact breaks `at` ms after the plug, for `gap` ms.
template <class Case>
void contact_breaks(Case& x, int runs, std::int64_t at, std::int64_t gap);

// A device that failed is exchanged while another port's try goes on.
template <class Case>
void exchanged_beside(Case& x, int runs);

// The sink goes on using a device that is gone.
template <class Case>
void still_in_use(Case& x, int runs);

// Every address is in use, then one is not.
template <class Case>
void no_address(Case& x, int runs);

// `stop` comes `at` ms after a device; then the ports are watched again.
template <class Case>
void stopped(Case& x, int runs, std::int64_t at);

// `stop` comes in the second try of a device that is mute.
template <class Case>
void stopped_second(Case& x, int runs);

// The controller stops `at` ms after a device has come.
template <class Case>
void halted(Case& x, int runs, std::int64_t at);

// run() ends `at` ms after a device has come, by a stop or (`halts`) with the controller. Nobody
// is told or asked anything after that, though the device leaves and comes again.
template <class Case>
void nothing_after(Case& x, int runs, std::int64_t at, bool halts);

// No frames from turn `at` on, for a while, with a device coming or (`going`) leaving. False
// if everything was over by then.
template <class Empty, class Case>
bool no_frames(Case& x, int runs, int at, bool going);

} // namespace detail

template <class Empty, class Make>
std::string root_watch_contract(Make make, int runs);

} // namespace vtr::usb::testing

#include <vtr/usb/testing/detail/root_watch_impl.hpp> // IWYU pragma: export

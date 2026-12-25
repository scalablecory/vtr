// What a program that uses usb::sockets and usb::stick is owed, for the tests of controllers
// (hosted): `sockets_contract<Empty>(make)` returns the first case that does not hold, or an
// empty string. `Empty`: while one lives the default pool has no frames
// (refused_frames::emptied_pool).
//
// `make()` gives a new bed as root_watch.hpp's, which also has the `pool` that its buffer() takes
// from, and plug() for a hub_model; with `plug_on(hub, port, device)` too, if its model has to know
// what is plugged into a hub. All devices are at full speed, and all are behind the first of its
// ports.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/stick.hpp>
#include <vtr/usb/testing/next_port.hpp>
#include <vtr/usb/testing/root_watch.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_storage.hpp>

namespace vtr::usb::testing {

namespace detail {

// What the teller of a socket_case was told.
struct socket_event {
  enum kind : std::uint8_t { came, left, failed } what;
  socket at{};
  std::string name; // name_of() of what came
  io::error why{};
  time::instant when{};
};

// A usb::sockets on a bed, with one that is told, one that takes what it is asked to, and a stick.
template <class Bed>
struct socket_case {
  using controller_type = std::remove_cvref_t<decltype(std::declval<Bed&>().controller())>;
  using timers = decltype(Bed::ex);
  // Told of everything.
  struct teller {
    socket_case* on;
    void connected(socket at, const device& found, std::span<const std::byte> configuration) {
      on->events.push_back(
          {socket_event::came, at, name_of(found, configuration), {}, on->bed->ex.now()});
      if (on->throws_at == at)
        throw vtr::state_conflict(errc::exists);
    }
    void disconnected(socket at) {
      on->events.push_back({socket_event::left, at, {}, {}, on->bed->ex.now()});
    }
    void failed(socket at, io::error why) {
      on->events.push_back({socket_event::failed, at, {}, why, on->bed->ex.now()});
    }
  };
  // Takes network adapters, one at a time, while `wants`.
  struct picker {
    static constexpr bool may_wish_reset = true;
    socket_case* on;
    bool wants = false, wishes = false, wishes_reset = false;
    std::optional<socket> has{};
    unsigned offers = 0;
    std::uint16_t only = 0; // the product that it takes; 0: any
    time::duration linger{};

    bool connected(socket at, const device& found, std::span<const std::byte>) {
      ++offers;
      bool known = false;
      for (const slow_device& net : on->nets)
        known |= net.number == found.descriptor.product && (only == 0 || only == net.number);
      if (!known || !wants || has)
        return false;
      has = at;
      return true;
    }
    task<void> disconnected(socket at) {
      if (linger != time::duration{})
        co_await on->bed->ex.sleep_for(linger);
      on->expect(has == at, "the taker is told of its own device");
      has.reset();
    }
    usb::wish wish() {
      if (std::exchange(wishes_reset, false))
        return wish::reset;
      return std::exchange(wishes, false) ? wish::offers : wish::none;
    }
  };
  struct ended : detached_hook {
    bool done = false;
    std::exception_ptr why{};
  };
  // Whether the stick may be used, and what it throws if not.
  struct choice {
    std::function<task<bool>(msc::disk<controller_type, timers>&, socket)> ask;
    task<bool> operator()(msc::disk<controller_type, timers>& on, socket at) const {
      return ask(on, at);
    }
  };
  using stick_type = stick<controller_type, timers, choice>;

  explicit socket_case(Bed& b);
  ~socket_case();

  void expect(bool holds, const std::string& what);
  void start();
  template <class Each>
  void go(time::duration span, Each each);
  void go(std::int64_t ms) {
    go(time::milliseconds(ms), [] {});
  }
  // Plugs `device` into a port of `into`.
  template <class Device>
  void put(hub_model& into, std::uint8_t port, Device* device) {
    if constexpr (requires { bed->plug_on(into, port, *device); })
      bed->plug_on(into, port, *device);
    else
      into.plug(port, device);
  }
  // Starts `work` beside the sockets; `hook.done` says when it has ended.
  void beside(task<void> work, ended& hook);

  [[nodiscard]] std::size_t count(typename socket_event::kind what, socket at) const;
  // The last word on `at` is `what`.
  [[nodiscard]] bool is(socket at, typename socket_event::kind what) const;
  [[nodiscard]] const socket_event* last(socket at) const;
  static constexpr socket in(std::uint8_t second = 0, std::uint8_t third = 0) {
    return socket{{static_cast<std::uint8_t>(Bed::numbers[0]), second, third}};
  }

  Bed* bed;
  std::string failed;
  std::vector<socket_event> events;
  std::optional<socket> throws_at;
  // The devices: `hub` is for the bed's port, `inner` for a port of it.
  breaking<hub_model> hub{std::uint8_t{4}}, inner{std::uint8_t{4}};
  std::array<slow_device, 3> nets{slow_device(0x0a01), slow_device(0x0b02), slow_device(0x0c03)};
  storage_model one{{.speed = usb::speed::full, .bulk_packet = 64}};
  storage_model two{{.speed = usb::speed::full, .bulk_packet = 64}};
  teller tell{this};
  picker pick{this};
  stick_type disk;
  sockets<controller_type, timers, picker, teller, stick_type> usb;
  io::cancel_source stop;
  ended run_hook;
};

// Runs `body(x)` on a new bed; what did not hold first.
template <class Make, class Body>
std::string sockets_on(Make& make, const std::string& name, Body body);

} // namespace detail

// What the contract is made of. A slow model has a test case for each, so that they can run as
// tests of their own (vtr_test's SHARDS).
enum class sockets_part : std::uint8_t {
  all,
  devices,    // what comes and goes, the stick, and a taker that throws
  broken_hub, // a hub that breaks at each of its requests
  stop,       // a stop, and a controller that halts, at each moment
  no_frames,  // no memory for a task, at each turn
};

template <class Empty, class Make>
std::string sockets_contract(Make make, sockets_part part = sockets_part::all);

} // namespace vtr::usb::testing

#include <vtr/usb/testing/detail/sockets_impl.hpp> // IWYU pragma: export

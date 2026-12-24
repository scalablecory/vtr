// What a program that enumerates one port after another is owed, for the tests of controllers and
// hubs (hosted): however an enumeration ends, the next one reaches the device of its own port,
// or fails. Never another device, and never while a second one still answers at address 0 (USB
// 2.0 has one device in the Default state at a time).
//
// `next_port_contract<Empty>(make)` ends the enumeration of port 0's device early in every way:
// at each of its requests by a stall, a bus error, silence, and an answer that is lost after
// the device has done what was asked; the same at each request to the hub, where the bed has
// one; at each turn of the loop by the device pulled out, the device exchanged for another
// before the driver looks at the port, a cancel, and a default pool that has no more frames for
// as long as an `Empty` lives (refused_frames::emptied_pool). After each, port 1 and the same
// port again give their own devices, in both orders. It returns the first case that does not
// hold, or an empty string.
//
// `make()` gives a new bed, owned by a smart pointer, for each case:
//   run(task, at, disturb): runs the task to its end, calling `disturb` at turn `at` of the
//     loop (never if at < 0); false if it does not end. `turns`: how many it took;
//   bring_up(which, address, scratch, device, stop): a task<io::result<void>> that resets port
//     `which` (0 or 1) and enumerates its device at `address`;
//   plug(which, device), unplug(which), enabled(which): the port as the model has it;
//   buffer(): a lease for `scratch`;
//   first_hub() (optional): the breaking<hub_model> that port 0 is on;
//   own_links (optional, constexpr): true if the ports share no bus (USB 3), so that each may
//     have a device at address 0.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/testing/sim_host.hpp>

namespace vtr::usb::testing {

// How a device breaks at one of its requests.
enum class breaks : std::uint8_t {
  never,
  stall,
  error,
  silent,      // it answers nothing from that request on
  lost_answer, // it does what is asked, and the host does not hear so
};

// A function that breaks at its request `at` (from 0) as `how` says.
template <class Function>
class breaking : public Function {
public:
  using Function::Function;
  breaks how = breaks::never;
  unsigned at = 0, seen = 0; // `seen`: the requests that it got

  reply control(const setup_packet& setup, std::span<const std::byte> out, bytes& in) override {
    if (how == breaks::silent && seen > at)
      return reply::nak;
    const bool now = how != breaks::never && seen == at;
    ++seen;
    if (now && how != breaks::lost_answer)
      return how == breaks::stall ? reply::stall : how == breaks::error ? reply::error : reply::nak;
    const reply answer = Function::control(setup, out, in);
    if (!now)
      return answer;
    this->after_status();
    return reply::error;
  }
};

// A device known by its product number.
class named_device : public breaking<ecm_model> {
public:
  explicit named_device(std::uint16_t product) : number(product) {
    device_descriptor[10] = static_cast<std::byte>(product & 0xff);
    device_descriptor[11] = static_cast<std::byte>(product >> 8);
  }
  std::uint16_t number;
  std::function<bool()> other_at_zero; // whether another device would answer at address 0
  unsigned collisions = 0;             // the requests at address 0 while one would

  reply control(const setup_packet& setup, std::span<const std::byte> out, bytes& in) override {
    if (address == 0 && other_at_zero && other_at_zero())
      ++collisions;
    return breaking<ecm_model>::control(setup, out, in);
  }
};

namespace detail {

// One case: two ports with a device each. `failed` says what did not hold first.
template <class Bed>
struct next_port_case {
  explicit next_port_case(Bed& on) : bed(&on) {
    for (const int which : {0, 1}) {
      if constexpr (!requires { requires Bed::own_links; })
        plugged(which).other_at_zero = [this, which] {
          return bed->enabled(1 - which) && plugged(1 - which).address == 0;
        };
      bed->plug(which, plugged(which));
    }
    spare.other_at_zero = devices[0].other_at_zero;
  }

  // The device on port `which`, or the last one that was.
  [[nodiscard]] named_device& plugged(int which) {
    return which == 0 && exchanged ? spare : devices[which];
  }
  // Another device on port 0, with no turn of the loop between the two.
  void exchange() {
    bed->unplug(0);
    exchanged = true;
    bed->plug(0, spare);
  }

  void expect(bool holds, const char* what) {
    if (!holds && failed.empty())
      failed = what;
  }

  // One enumeration of port `which`; a frame that is refused is a failure of it.
  static task<void> attempt(next_port_case& self, int which, io::cancel_token stop, bool& out_ok) {
    out_ok = false;
    lease scratch = self.bed->buffer();
    try {
      const auto done =
          co_await self.bed->bring_up(which, self.next_address, scratch, self.found[which], stop);
      out_ok = done.has_value();
    } catch (const vtr::out_of_space&) {
    }
  }

  // Port 0's enumeration, disturbed at turn `turn`. True if it succeeded.
  bool first(int turn, const std::function<void()>& disturb, io::cancel_token stop) {
    bool ok = false;
    expect(bed->run(attempt(*this, 0, stop, ok), turn, disturb), "the first enumeration ends");
    // Of a device that was exchanged: the new one if it was asked anything, and never both.
    if (ok)
      expect(found[0].descriptor.product == (spare.seen != 0 ? spare : devices[0]).number,
             "the device that answered last is the one found");
    next_address += ok;
    placed[0] = ok && !exchanged;
    return ok;
  }

  // Port `which` gives its own device, at the first address that is free. The other device is
  // asked nothing, and keeps the address it was given.
  void reaches(int which) {
    const unsigned others = plugged(1 - which).seen;
    bool ok = false;
    expect(bed->run(attempt(*this, which, {}, ok), -1, {}), "the next enumeration ends");
    expect(plugged(1 - which).seen == others, "the other port's device is asked nothing");
    expect(!placed[1 - which] || (bed->enabled(1 - which) && plugged(1 - which).address != 0),
           "the other port's device keeps its address");
    expect(ok, "the next enumeration succeeds");
    placed[which] = ok;
    if (!ok)
      return;
    expect(found[which].descriptor.product == plugged(which).number, "the port's own device");
    ++next_address;
  }

  void reaches_both(bool other_first, bool replug = false) {
    placed[0] = placed[0] && !replug;
    if (other_first)
      reaches(1);
    if (replug)
      bed->plug(0, devices[0]);
    reaches(0);
    if (!other_first)
      reaches(1);
  }

  [[nodiscard]] unsigned collisions() const {
    return devices[0].collisions + devices[1].collisions + spare.collisions;
  }

  Bed* bed;
  std::array<named_device, 2> devices{named_device(0x0a01), named_device(0x0b02)};
  named_device spare{0x0c03}; // what port 0's is exchanged for
  bool exchanged = false;
  std::array<device, 2> found{};
  std::array<bool, 2> placed{}; // enumerated, and still plugged in
  std::uint8_t next_address = 10;
  std::string failed;
};

inline constexpr const char* one_at_zero = "one device at address 0 at a time";
inline constexpr std::array ways{
    std::pair{breaks::stall, "a stall"}, std::pair{breaks::error, "an error"},
    std::pair{breaks::silent, "silence"}, std::pair{breaks::lost_answer, "a lost answer"}};

// What ends an enumeration at a turn of the loop.
enum class ending : std::uint8_t { pulled_out, exchanged, canceled, no_frame };

inline std::string told(const std::string& failed, const char* how, int at, bool other_first) {
  return failed + ", after " + how + " at " + std::to_string(at) +
         (other_first ? ", then the other port" : ", then the same port");
}

// The device breaks at each of its requests.
template <class Bed, class Make>
std::string device_breaks(Make& make, bool other_first) {
  for (const auto& [how, name] : ways) {
    bool reached = true;
    int at = 0;
    for (; reached; ++at) {
      const auto bed = make();
      next_port_case<Bed> x(*bed);
      x.devices[0].how = how;
      x.devices[0].at = static_cast<unsigned>(at);
      const bool ok = x.first(-1, {}, {});
      reached = x.devices[0].seen > static_cast<unsigned>(at);
      x.expect(ok != reached, "a request that breaks fails the enumeration, and no other does");
      x.devices[0].how = breaks::never;
      x.reaches_both(other_first);
      x.expect(x.collisions() == 0, one_at_zero);
      if (!x.failed.empty())
        return told(x.failed, name, at, other_first);
    }
    if (at < 4) // the short read, SET_ADDRESS, the descriptor, then none
      return told("too few requests", name, at, other_first);
  }
  return {};
}

// The hub breaks at each of its requests, while the device answers or breaks as well.
template <class Bed, class Make>
std::string hub_breaks(Make& make, bool other_first, breaks device, bool leaves_one) {
  for (const auto& [how, name] : ways) {
    bool reached = true;
    int at = 0;
    for (; reached; ++at) {
      const auto bed = make();
      next_port_case<Bed> x(*bed);
      x.devices[0].how = device;
      auto& hub = bed->first_hub();
      hub.at = hub.seen + static_cast<unsigned>(at);
      hub.how = how;
      (void)x.first(-1, {}, {});
      reached = hub.seen > hub.at;
      hub.how = x.devices[0].how = breaks::never;
      x.reaches_both(other_first);
      if (!leaves_one)
        x.expect(x.collisions() == 0, one_at_zero);
      if (!x.failed.empty())
        return told(x.failed + ", the hub's", name, at, other_first);
    }
    if (at < 5) // the port's status, its reset, the status, the change cleared, then none
      return told("too few requests, the hub's", name, at, other_first);
  }
  return {};
}

// Something ends the enumeration at each turn of the loop.
template <class Bed, class Empty, class Make>
std::string ends_at_a_turn(Make& make, bool other_first, bool leaves_one) {
  constexpr int most = 5000; // more turns than any enumeration takes
  for (const auto& [what, name] :
       {std::pair{ending::pulled_out, "the device pulled out"},
        std::pair{ending::exchanged, "the device exchanged"},
        std::pair{ending::canceled, "a cancel"}, std::pair{ending::no_frame, "a refused frame"}}) {
    bool reached = true;
    int at = 0;
    for (; reached; ++at) {
      const auto bed = make();
      next_port_case<Bed> x(*bed);
      io::cancel_source stop;
      std::optional<Empty> empty;
      const auto disturb = [&, ends = what] {
        if (ends == ending::pulled_out)
          bed->unplug(0);
        else if (ends == ending::exchanged)
          x.exchange();
        else if (ends == ending::canceled)
          stop.request_cancel();
        else
          empty.emplace();
      };
      (void)x.first(at, disturb, stop.token());
      empty.reset();
      reached = bed->turns > at;
      x.reaches_both(other_first, what == ending::pulled_out && reached);
      if (what != ending::no_frame || !leaves_one)
        x.expect(x.collisions() == 0, one_at_zero);
      if (x.failed.empty() && at == most)
        x.failed = "no end";
      if (!x.failed.empty())
        return told(x.failed, name, at, other_first);
    }
    if (at < 10)
      return told("too few turns", name, at, other_first);
  }
  return {};
}

} // namespace detail

// `leaves_one`: after a refused frame, or a hub that breaks, port 0's device may still be at
// address 0 while port 1's is enumerated, for two ports that no single object knows (a hub's,
// then a root port). Each port has to give its own device all the same.
template <class Empty, class Make>
std::string next_port_contract(Make make, bool leaves_one = false) {
  using bed_type = typename std::invoke_result_t<Make&>::element_type;
  std::string failed;
  for (const bool other_first : {true, false}) {
    if (failed.empty())
      failed = detail::device_breaks<bed_type>(make, other_first);
    if constexpr (requires(bed_type& bed) { bed.first_hub(); }) {
      if (failed.empty())
        failed = detail::hub_breaks<bed_type>(make, other_first, breaks::never, leaves_one);
      if (failed.empty())
        failed = detail::hub_breaks<bed_type>(make, other_first, breaks::stall, leaves_one);
    }
    if (failed.empty())
      failed = detail::ends_at_a_turn<bed_type, Empty>(make, other_first, leaves_one);
  }
  return failed;
}

} // namespace vtr::usb::testing

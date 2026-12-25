// Tells a program what is plugged into a controller's root ports and what is pulled out.
//
//   struct my_sink {
//     void connected(usb::place at, const usb::device& found,
//                    std::span<const std::byte> configuration);
//     vtr::task<void> disconnected(usb::place at);
//     void failed(usb::place at, vtr::io::error why);
//   };
//   usb::root_watcher ports(controller, timers, sink);
//   co_await ports.run(scratch, stop);
//
// It resets each port that has a device, gives the device an address, reads its first
// configuration and tells the sink:
//   - connected(at, found, configuration): once for each device. It copies `found`, starts a
//     task of its own if it wants one, and returns. `configuration` is good until then.
//   - disconnected(at): the device of a connected() is gone, its port went off, or the controller
//     stopped. Its requests end with not_connected, or closed after a stop. It returns when
//     nothing uses `found` any more. Until then the port is left alone, nobody gets the address,
//     and this run() serves no other port, though it looks at them.
//   - failed(at, why): a device was tried twice in vain. It is asked nothing more until it is
//     pulled out. timed_out is a device that is there but puts off its answer (NAK),
//     message_too_long a configuration larger than `scratch` (one try), io_failure a descriptor
//     that does not parse, or no answer at all; the others are the controller's (host.hpp).
//     no_buffer_space is not the device's fault: no memory for a coroutine frame or in the
//     controller, no slot in it, or no address free. It is told once, uses up no try, and the
//     port is tried again every root_memory_period, so connected() may still follow.
// A device that was never connected() gets no disconnected(). Of one that leaves while it is
// tried nothing is told.
//
// Tries: the first has root_first_limit for all the device's requests together, so that one that
// is mute does not hold up the other ports for long. The second gives each request the time that
// USB allows (request_limit, 5 s), and waits until every other port had its first. When another
// port has news it gives way, and begins again later; the fourth time it runs to its end.
//
// Several devices at a time: as many run()s, each with a `scratch` of its own
// (`co_await vtr::when_all(ports.run(one, stop), ports.run(two, stop))`).
//
// The ports are looked at every root_look_period. A device that failed and is exchanged for
// another in less time is not noticed; one that is connected is, since the driver lost it.
//
// Addresses come from bus(), a shared_bus (shared_bus.hpp): the program's hubs take it in the
// controller's place, and nothing on the controller goes past it.
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/shared_bus.hpp>

namespace vtr::usb {

inline constexpr time::duration root_look_period = time::milliseconds(100);
inline constexpr time::duration root_first_limit = time::seconds(1);
inline constexpr time::duration root_memory_period = time::milliseconds(250);
// How often a second try gives way to the news of other ports.
inline constexpr unsigned root_give_ways = 3;

// Where a device is plugged in: a port (from 1) of the hub with this address, 0 for the
// controller itself.
struct place {
  std::uint8_t hub = 0, port = 0;
  friend constexpr bool operator==(const place&, const place&) = default;
};

// What hears of the devices (above). What connected() and failed() throw comes out of run(), and
// that device counts as told.
// disconnected() throws nothing but vtr::out_of_space, for a frame that is refused, and is then
// called again.
template <class S>
concept port_sink = requires(S& s, place at, const device& found,
                             std::span<const std::byte> configuration, io::error why) {
  s.connected(at, found, configuration);
  { s.disconnected(at) } -> std::same_as<task<void>>;
  s.failed(at, why);
};

// A controller with numbered root ports (xhci::host).
template <class H>
concept numbered_ports = requires(H& h, unsigned n) {
  { h.ports() } -> std::convertible_to<unsigned>;
  { h.port(n) } -> std::same_as<port_status>;
  h.set_port_reset(n, true);
};

// A controller that root_watcher takes: with numbered root ports, or itself its only one
// (dwc2::host). ready(): it runs. If a port may be enabled with another device in it than the
// one that was enumerated there, has(address) says whether a device is still the same.
template <class H>
concept watched_controller =
    host_controller<H> && (numbered_ports<H> || root_hub<H>) && requires(const H& h) {
      { h.ready() } -> std::same_as<bool>;
    };

// What a root_watcher did.
struct root_watch_stats {
  std::uint32_t tries = 0;     // enumerations begun
  std::uint32_t connects = 0;  // devices told as connected
  std::uint32_t failures = 0;  // devices given up
  std::uint32_t gave_way = 0;  // second tries put off for another port
  std::uint32_t no_memory = 0; // tries and disconnected() that wait for memory or an address
};

// Watches the root ports of the controller H, and tells the sink (above).
template <watched_controller H, io::timer_service T, port_sink Sink>
class root_watcher {
public:
  // The three outlive the watcher.
  root_watcher(H& controller, T& timers, Sink& sink) noexcept
      : bus_(controller), timers_(&timers), sink_(&sink) {}
  root_watcher(const root_watcher&) = delete;
  root_watcher& operator=(const root_watcher&) = delete;

  // Watches the ports until `stop`, or until the controller has stopped and every device was told
  // as disconnected(). `stop` ends a try at once, and waits for a disconnected() that is under way;
  // the devices stay, the sink is not told, and a later run() goes on from there. `scratch`: at
  // least scratch_bytes, room for the largest configuration in whole control packets, and what the
  // controller's DMA asks of a buffer. It is the caller's again at the end, but empty if the
  // controller did not give it back.
  task<void> run(vtr::lease& scratch, io::cancel_token stop);

  // The device on `port` is told as disconnected(), and then met anew behind a reset of the port,
  // as if it had been pulled out and put back. Does nothing for a port without a connected one.
  void meet_again(unsigned port) noexcept {
    if (record(port).now == up)
      record(port).now = gone;
  }

  [[nodiscard]] shared_bus<H>& bus() noexcept { return bus_; }
  [[nodiscard]] const root_watch_stats& stats() const noexcept { return stats_; }

private:
  static constexpr unsigned most_ports = numbered_ports<H> ? 255 : 1;

  enum state : std::uint8_t {
    vacant,
    first,                                 // its device has not been tried
    second,                                // tried once; + n: the second try gave way n times
    second_last = second + root_give_ways, // it gives way no more
    given_up,                              // told as failed()
    up,                                    // told as connected()
    gone,                                  // disconnected() is due
  };
  struct port_record {
    std::uint8_t address = 0; // its device's, in use on the bus; 0: none
    std::uint8_t now : 4 = vacant;
    std::uint8_t starved : 1 = 0; // waits for memory_due_
    std::uint8_t told : 1 = 0;    // no_buffer_space was told
    std::uint8_t busy : 1 = 0;    // a run() is at it
  };
  static_assert(sizeof(port_record) == 2);

  // What run() does with one port, and the look at the others meanwhile.
  struct step {
    step(unsigned n, vtr::lease& room, io::cancel_token t) noexcept
        : port(n), scratch(&room), stop(t), request(t) {}
    unsigned port;
    vtr::lease* scratch;
    io::cancel_token stop;
    io::linked_cancel_source request; // ends the try
    io::cancel_source over;           // ends the look
    bool gives_way = false, gave_way = false;
    bool reset = false; // the port was reset: the device is at address 0 until it has its own
    device found{};
  };
  // Ends the look beside a step, however the step ends.
  struct ends {
    io::cancel_source* over;
    explicit ends(step& s) noexcept : over(&s.over) {}
    ends(const ends&) = delete;
    ends& operator=(const ends&) = delete;
    ~ends() { over->request_cancel(); }
  };
  // The root port of a try: its reset gives the former device's address back, and a first try's
  // time begins at the end of the reset.
  struct tried_port {
    root_watcher* watcher;
    step* at;
    bool limited;
    std::optional<typename T::deadline> limit{};

    port_status port() { return watcher->status(at->port); }
    void set_port_reset(bool on);
  };

  [[nodiscard]] unsigned ports() const noexcept;
  [[nodiscard]] port_status status(unsigned port) noexcept;
  [[nodiscard]] port_record& record(unsigned port) noexcept { return ports_[port - 1]; }
  [[nodiscard]] static place at(unsigned port) noexcept {
    return {0, static_cast<std::uint8_t>(port)};
  }
  // Whether the device that got `address` is still on `port`, and works.
  [[nodiscard]] bool stays(unsigned port, std::uint8_t address) noexcept;
  void vacate(unsigned port) noexcept;
  void look() noexcept;
  // The first port from `port` on that is in one of these states and may be served; 0: none.
  [[nodiscard]] unsigned find_due(state from, state to, unsigned port = 1) const noexcept;
  // Whether a disconnected() or a first try is due.
  [[nodiscard]] bool news() const noexcept;
  // Whether another run() has a first try, which a try at address 0 keeps waiting.
  [[nodiscard]] bool waited_for() const noexcept;
  void gives_way(unsigned port) noexcept { ++record(port).now, ++stats_.gave_way; }
  // Whether a device was told as connected() and not yet as disconnected().
  [[nodiscard]] bool owes_news() noexcept;
  // No memory for what `port` is due: later. False if it is not due anything.
  bool starve(unsigned port);
  void try_failed(step& s, io::error why);

  // `noinline` keeps Clang from putting their frames into their caller's.
  [[gnu::noinline]] task<void> serve(unsigned port, vtr::lease& scratch, io::cancel_token stop);
  [[gnu::noinline]] task<void> look_beside(step& s);
  [[gnu::noinline]] task<void> tell_gone(step& s);
  [[gnu::noinline]] task<void> try_device(step& s);
  [[gnu::noinline]] task<io::result<void>> meet(step& s, vtr::lease& scratch);

  shared_bus<H> bus_;
  T* timers_;
  Sink* sink_;
  time::instant memory_due_ = time::instant::max(); // when the starved ports are due again
  root_watch_stats stats_{};
  std::array<port_record, most_ports> ports_{};
};

} // namespace vtr::usb

#include <vtr/usb/detail/root_watch_impl.hpp> // IWYU pragma: export

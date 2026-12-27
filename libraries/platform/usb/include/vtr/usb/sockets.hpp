// Every device in every socket of a controller, directly or behind hubs, given to whoever in the
// program wants it.
//
//   usb::stick stick(controller, time);
//   usb::sockets usb(controller, time, buffers, my_doorman, stick);
//   co_await usb.run(stop);
//
// `my_doorman` and `stick` are takers. Each new device is offered to them in this order:
//
//   struct my_mice {
//     bool connected(usb::socket at, const usb::device& found,
//                    std::span<const std::byte> configuration);
//     vtr::task<void> disconnected(usb::socket at);
//     void failed(usb::socket at, vtr::io::error why); // optional
//     usb::wish wish();                                // optional
//   };
//   - connected: true if it takes the whole device. It copies `found`, starts a task of its own if
//     it needs one, and returns; `configuration` (the first one, whole) is good until then. The
//     device has an address and no configuration set.
//   - disconnected: a device that it took is gone, or the controller stopped. Its requests end
//     with an error. The task ends when nothing uses the device any more; until then nobody gets
//     its address. It throws nothing but vtr::out_of_space, and is then called again.
//   - failed: a device or a hub that cannot be used, of which nothing more is told until it is
//     pulled out. timed_out: it puts off its answers. message_too_long: its configuration is
//     larger than a buffer. unsupported: a hub of USB 3, or one with five others before it.
//     io_failure and the others: no answers, or none that make sense. no_buffer_space is not the
//     device's fault: too little memory, or no address free. It is told once, and tried again
//     until it goes: connected() may still follow, or was called already, for a hub.
//   - wish: asked every look_period; what it returns is done once. wish::reset is only for a taker
//     that says so (`static constexpr bool may_wish_reset = true;`): its device then goes, with a
//     disconnected(), and is met anew behind a reset of its socket, as if somebody had pulled it
//     out and put it back. A hub that does not carry that out has its device stay: wish again.
// One that has work of its own beside its devices (`static constexpr bool runs_in_sockets = true;`
// and `vtr::task<void> run(vtr::io::cancel_token stop);`) is run by run(), as long as that runs. If
// it ends early the sockets go on without it; what it throws ends them as below.
// One whose connected() returns nothing takes nothing: it is told of each device once, wherever it
// stands in the list, and its disconnected(), optional and not a task, of each that is gone.
//
// A device that nobody took keeps its address, and is offered again when a taker has let go of
// a device, or wishes so.
//
// Hubs of USB 2 that no taker wants are served by a task each, as many as there are, whose frame
// comes from the frame allocator and lives until the hub is pulled out. On a controller without
// split transactions what is slower than its hub is unsupported (hub.hpp). A hub of USB 3 is two:
// the half of USB 2 works, and the other is told as failed.
//
// A device behind a hub is tried twice, as root_watcher does it on the controller's sockets: a
// mute one keeps the hub's other sockets waiting for a second, then once more for up to
// request_limit for each request.
//
// Buffers: one while run() runs, one for each hub, and one more for a moment for each device that
// comes. Each has scratch_bytes or more, room for the largest configuration in whole control
// packets, and what the controller's DMA asks for.
//
// A `sockets` has the controller to itself: nobody else resets its ports or gives addresses.
// Class drivers use the controller beside it. run() panics if it finds a port that somebody else
// has enabled before it; later it does not see that.
//
// It is a boundary for exceptions: the first one that a taker's connected(), failed(), wish() or
// run() throws is kept while everything ends, and leaves through run().
#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <span>
#include <tuple>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb/enumerate.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/hub_watch.hpp>
#include <vtr/usb/root_watch.hpp>
#include <vtr/usb/shared_bus.hpp>
#include <vtr/usb/socket.hpp>

namespace vtr::usb {

// How often takers are asked for a wish.
inline constexpr time::duration look_period = time::milliseconds(100);
// How long a hub that is lost may take to be seen as pulled out, before it is told as failed.
inline constexpr time::duration lost_hub_limit = time::seconds(1);

// What a taker wants done, once.
enum class wish : std::uint8_t {
  none,
  offers, // offer me again what nobody has
  reset,  // reset the socket of each device that I have (above)
};

// A taker that may wish for a reset (above): one that does not costs a program nothing.
template <class Taker>
concept reset_wisher = requires { requires Taker::may_wish_reset; };

// A taker that is run beside the sockets (above): one that is not costs a program nothing.
template <class Taker>
concept sockets_runner = requires(Taker& t, io::cancel_token stop) {
  requires Taker::runs_in_sockets;
  { t.run(stop) } -> std::same_as<task<void>>;
};
// Told of each device, and takes none (above).
template <class Taker>
concept device_teller =
    requires(Taker& t, socket at, const device& found, std::span<const std::byte> configuration) {
      { t.connected(at, found, configuration) } -> std::same_as<void>;
    };
// One that takes devices, or is only told of them (above).
template <class Taker>
concept device_taker = device_teller<Taker> || requires(Taker& t, socket at, const device& found,
                                                        std::span<const std::byte> configuration) {
  { t.connected(at, found, configuration) } -> std::same_as<bool>;
  { t.disconnected(at) } -> std::same_as<task<void>>;
};

// Any pool whose try_acquire() gives a lease, without its type.
class buffer_source {
public:
  template <class Pool>
    requires(!std::same_as<Pool, buffer_source>)
  explicit buffer_source(Pool& pool) noexcept
      : pool_(&pool), take_([](void* from) noexcept -> vtr::lease {
          return static_cast<Pool*>(from)->try_acquire();
        }) {}
  [[nodiscard]] vtr::lease try_acquire() noexcept { return take_(pool_); }

private:
  void* pool_;
  vtr::lease (*take_)(void*) noexcept;
};

// The sockets of the controller H, and of every hub on it, for the takers (above).
template <watched_controller H, io::timer_service T, device_taker... Takers>
class sockets {
public:
  // All of them outlive the object.
  template <class Pool>
  sockets(H& controller, T& timers, Pool& buffers, Takers&... takers) noexcept
      : timers_(&timers), buffers_(buffers), takers_(takers...), root_(controller, timers, told_) {
    tasks_.on_failure = [](detached_hook* self, std::exception_ptr why) noexcept {
      static_cast<hub_tasks*>(self)->all->keep(
          std::move(why)); // NOLINT(performance-move-const-arg)
    };
    tasks_.on_done = [](detached_hook* self) noexcept { --static_cast<hub_tasks*>(self)->running; };
  }
  sockets(const sockets&) = delete;
  sockets& operator=(const sockets&) = delete;
  ~sockets() { VTR_ASSERT(over_ == nullptr && tasks_.running == 0); }

  // Serves the sockets until `stop`: the hubs' tasks have ended then, the devices stay as they
  // are, and nobody is told; takers get their requests ended by the program's own `stop`. It is
  // the object's last run, since the hubs' devices are known no more: another one panics. Or until
  // the controller has stopped, after every device was told as gone; then it may run again.
  // Throws: what a taker threw, once everything has ended, as after a stop; `out_of_space`
  // (no_buffer_space) without a buffer or a coroutine frame to begin with, and then nothing was
  // done.
  task<void> run(io::cancel_token stop);

  // For any_keyboard and any_scanner, before run(): the ports that are enabled were so by an object
  // of this class that has ended, and nobody uses the devices.
  void follows_another() noexcept { follows_ = true; }

  // The hubs that are served now.
  [[nodiscard]] std::uint32_t hubs() const noexcept { return tasks_.running; }
  [[nodiscard]] const root_watch_stats& stats() const noexcept { return root_.stats(); }
  // Which addresses are in use.
  [[nodiscard]] shared_bus<H>& bus() noexcept { return root_.bus(); }

private:
  using bus_type = shared_bus<H>;

  // Who has the device of a record: nobody, a taker (1 for the first), or this class as a hub.
  enum owner : std::uint8_t {
    nobody = 0,
    hub_up = 254,  // its task serves it, or ends
    hub_dead = 255 // it was told as failed
  };
  static_assert(sizeof...(Takers) < hub_up);
  // A device that has an address: what it takes to ask it again, and who has it.
  struct record {
    std::uint8_t address = 0; // 0: no device
    std::uint8_t has = nobody;
    std::uint16_t packet = 0; // of its control pipe
    usb::speed speed = usb::speed::full;
    std::uint8_t offer : 1 = 0;   // it is to be offered to the takers again
    std::uint8_t hungry : 1 = 0;  // the same, once some time has passed
    std::uint8_t starved : 1 = 0; // no_buffer_space was told
    std::uint8_t told : 1 = 0;    // the tellers know of it
    std::uint8_t busy : 1 = 0;    // offer_again() or renew() is at it
    std::uint8_t renewed : 1 = 0; // its socket is to be reset
  };
  // A record and where its device is.
  struct spot {
    record* of = nullptr;
    socket at{};
  };

  // What the controller's own ports are told to.
  struct root_ports {
    sockets* all;
    void connected(place at, const device& found, std::span<const std::byte> configuration) {
      all->met(all->spot_of(at), found, configuration);
    }
    task<void> disconnected(place at) { return all->part(all->spot_of(at)); }
    void failed(place at, io::error why) { all->tell_failed(all->spot_of(at).at, why); }
  };
  struct hub_node;
  // What one hub's ports are told to.
  struct hub_ports {
    static constexpr bool may_wish_looks = (reset_wisher<Takers> || ...); // renew()
    hub_node* hub;
    task<bool> connected(std::uint8_t port, io::cancel_token stop) {
      return hub->all->meet(*hub, port, stop);
    }
    task<void> disconnected(std::uint8_t port) { return hub->all->part(hub->spot_of(port)); }
  };
  using hub_driver = hub_device<bus_type, T, buffer_source>;
  // A hub that is served, in its task's frame.
  struct hub_node : list_hook {
    hub_node(sockets& of, const spot& where, const device& found)
        : all(&of), mine(where.of), at(where.at), dev(found), stop(of.over_->token()),
          driver(of.root_.bus(), *of.timers_, of.buffers_) {
      of.hubs_.push_back(*this);
    }
    hub_node(const hub_node&) = delete;
    hub_node& operator=(const hub_node&) = delete;
    ~hub_node() { intrusive_list<hub_node>::erase(*this); }

    [[nodiscard]] spot spot_of(std::uint8_t port) noexcept {
      return {&ports[port - 1], at.behind(port)};
    }

    sockets* all;
    record* mine; // the hub's own, of the hub or the controller that it is plugged in to
    socket at;
    device dev;
    io::linked_cancel_source stop;
    bool pulled = false; // part() waits for this task's end
    std::array<record, hub_max_ports> ports{};
    hub_driver driver;
    hub_ports told{this};
    hub_watcher<hub_driver, hub_ports> watcher{driver, told};
  };
  struct hub_tasks : detached_hook {
    sockets* all;
    std::uint32_t running = 0;
  };

  [[nodiscard]] spot spot_of(place at) noexcept {
    return {&ports_[at.port - 1], socket{{at.port}}};
  }
  template <class F>
  void each_spot(F&& act);
  [[nodiscard]] bool stopping() const noexcept { return over_->token().requested(); }
  // Panics if this run() may not begin.
  void check_begin();
  void keep(std::exception_ptr why) noexcept;

  // --- one device ---
  // It has its address, and was not offered yet.
  void met(spot s, const device& found, std::span<const std::byte> configuration);
  // Offers it, and serves it here if it is a hub that nobody wants.
  void offer(spot s, const device& found, std::span<const std::byte> configuration);
  template <std::size_t Index>
  void offer_to(spot s, const device& found, std::span<const std::byte> configuration);
  void open_hub(spot s, const device& found);
  void starve(spot s);
  void tell_failed(socket at, io::error why);
  template <std::size_t Index>
  task<void> tell_taker_gone(std::uint8_t has, socket at);
  void tell_tellers_gone(socket at);
  // It is gone: ends when nobody uses it any more. Called again after vtr::out_of_space.
  [[gnu::noinline]] task<void> part(spot s);
  // While one lives, part() waits for it, and asks `stop` to end it.
  struct at_work {
    sockets* all;
    record* of;
    at_work(sockets& a, record& r, io::linked_cancel_source& stop) noexcept : all(&a), of(&r) {
      of->busy = 1;
      all->offer_stop_ = &stop;
    }
    at_work(const at_work&) = delete;
    at_work& operator=(const at_work&) = delete;
    ~at_work() {
      of->busy = 0;
      all->offer_stop_ = nullptr;
    }
  };
  // Reads what an offer needs from the device again.
  [[gnu::noinline]] task<void> offer_again(spot s);
  // Turns the device's port off, so that its hub, or the controller's own, tells of it as gone.
  [[gnu::noinline]] task<void> renew(spot s)
    requires(reset_wisher<Takers> || ...);
  // Does so for each device whose taker wished it.
  [[gnu::noinline]] task<void> renew_all()
    requires(reset_wisher<Takers> || ...);

  // --- hubs ---
  [[nodiscard]] hub_node* node_of(const record* mine) noexcept;
  [[gnu::noinline]] task<void> serve_hub(spot s, const device& found);
  [[gnu::noinline]] task<void> let_go(hub_node& hub);
  [[nodiscard]] bool settled(hub_node& hub) noexcept;
  // The device on a hub's port, up to its offer: false if there is none that works.
  [[gnu::noinline]] task<bool> meet(hub_node& hub, std::uint8_t port, io::cancel_token stop);
  [[gnu::noinline]] task<io::result<void>> try_device(hub_node& hub, std::uint8_t port,
                                                      vtr::lease& scratch, device& out_found,
                                                      bool limited, io::cancel_token stop);

  // --- run()'s two halves ---
  task<void> watch_root(vtr::lease& scratch);
  task<void> look_after_offers();
  // And the takers that are run beside them: none or one task of each.
  template <std::size_t Index>
  task<void> run_taker();
  template <std::size_t Index>
  auto taker_tasks();
  [[nodiscard]] bool wished();
  void mark_offers();

  T* timers_;
  buffer_source buffers_;
  std::tuple<Takers&...> takers_;
  io::linked_cancel_source* over_ = nullptr;       // run()'s, while it runs: everything ends
  io::linked_cancel_source* offer_stop_ = nullptr; // offer_again()'s or renew()'s, while it runs
  std::exception_ptr failure_{};                   // the first of the takers'
  bool ended_ = false;                             // no other run()
  bool follows_ = false;                           // follows_another()
  hub_tasks tasks_{{}, this};
  intrusive_list<hub_node> hubs_{};
  std::array<record, numbered_ports<H> ? 255 : 1> ports_{}; // the controller's own
  root_ports told_{this};
  root_watcher<H, T, root_ports> root_;
};

template <class H, class T, class Pool, class... Takers>
sockets(H&, T&, Pool&, Takers&...) -> sockets<H, T, Takers...>;

} // namespace vtr::usb

#include <vtr/usb/detail/sockets_impl.hpp> // IWYU pragma: export

// A virtual machine on Hyper-V, as its program sees it (decision 0265): its loop, the devices
// that the host offers, and memory to share with them.
//
//   vtr::task<void> keep_diary(hv::guest& vm, hv::disk_controller& controller) {
//     co_await controller.start();
//     ...
//   }
//   hv::disk_controller controller(vm);
//   vm.run(keep_diary(vm, controller));
//
// `machine` (machine.hpp) is the real one, for an image, and `testing::machine`
// (testing/machine.hpp) is on a simulated host. A program takes a `guest&` and runs on both.
// It knows its devices, as each is made with it (device.hpp).
//
// The host may keep memory that it was given and never say that it is done with it. Such memory
// is given to nobody else, so what a program shares need not be static. The machine gets it back
// when it leaves the bus, now or in a later run(); a machine that is destroyed before loses it.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/hyperv/detail/guest_run.hpp>
#include <vtr/hyperv/detail/run_end.hpp>
#include <vtr/hyperv/guest_error.hpp>
#include <vtr/hyperv/time_sync.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

class device;                         // device.hpp
enum class power_wish : std::uint8_t; // shutdown.hpp

// The machine. All of it runs on one core. Make it before its devices, so that it is destroyed
// after them: one that is destroyed first panics.
class guest {
public:
  guest(const guest&) = delete;
  guest& operator=(const guest&) = delete;

  // Joins the host's bus, runs `program` to its end, stops the devices and leaves the bus, on every
  // way out; and returns what `program` returned, or throws what left it. What goes wrong after the
  // program is for trouble(). May be called again, but not while it runs: that panics.
  //
  // The leave takes as long as the host flushes its disks, up to 100 s; but a second when the
  // program failed, or the host was just silent. What that was too short for, the next run() waits
  // for before it begins.
  //
  // A program that returns a power_wish (shutdown.hpp), or nothing or one, returns it also when it
  // failed after the host had our yes: the host waits for this machine to go.
  //
  // Throws, when the program could not begin: vmbus::connect's failures, with
  // `guest_error::bus_silent` for a silent host; `guest_error::memory_kept` for one that has still
  // not let go of the last run; `out_of_space` without memory for the coroutines, those of the end
  // among them.
  template <class T>
  T run(task<T> program);
  // The same as a task, for who has the loop already and calls poll() and wait() in it: from the
  // join to the leave, with `program` between them. A wish is not looked at.
  // Throws: as run(), with `out_of_space` when it is awaited.
  task<void> on_bus(task<void> program);
  // What went wrong as the last run() ended, for the person who runs the program: a static text,
  // or null when nothing did. After `guest_error::memory_kept` the host still has the memory that
  // it was given, which nobody else gets; the next run() asks for it again.
  [[nodiscard]] const char* trouble() const noexcept { return end_.trouble(); }

  [[nodiscard]] exec::executor& loop() noexcept { return *loop_; }
  // The first of the devices of a class (scsi_class, network_class) that the host offers.
  [[nodiscard]] std::optional<channel_offer> first(const guid& device_class) const noexcept {
    return bus_->find_offer(device_class);
  }
  // Memory for a device: `count` pages, page aligned, which come back with the lease.
  // Throws: `out_of_space` (`guest_error::no_memory`).
  [[nodiscard]] lease pages(std::size_t count);

  // --- for who writes a driver ----------------------------------------------------------
  [[nodiscard]] vmbus& bus() noexcept { return *bus_; }
  [[nodiscard]] vmbus_interrupts& interrupts() noexcept { return *interrupts_; }
  // The number of the one processor that the devices interrupt.
  [[nodiscard]] std::uint32_t vp() const noexcept { return vp_; }
  // Whether a program runs, or run() begins or ends one.
  [[nodiscard]] bool running() const noexcept { return running_; }
  // Says whether a wait for the host's answer that ends now was in vain: how long run() waits
  // when it leaves depends on it.
  void heard(bool answered) noexcept {
    silent_at_ = answered ? std::nullopt : std::optional(loop_->now());
  }
  // Says, before the program ends, that the host has memory which is somebody else's afterwards, as
  // frames that it did not send: the leave then gets its whole time, whatever the host was asked
  // in vain before it.
  void needs_memory_back() noexcept { end_.memory_is_lent(); }
  // What the host told of the time in this boot, for read_host_time to fill and to read.
  [[nodiscard]] std::optional<host_time>& told_time() noexcept { return *told_; }
  // The wish that the host has our yes to, for shutdown_requested to fill and to read: it is
  // never forgotten, as the host does not say it again.
  [[nodiscard]] std::optional<power_wish>& granted_wish() noexcept { return granted_; }

  // --- the machine as an io::blocking_event_source, for who has the loop ----------------
  // Its interrupts, the bus, and then its devices.
  bool poll() noexcept;
  // Every sleep of the core goes through it, else the network's packets wake nobody. It returns at
  // once when one came since the last poll().
  void wait(time::instant deadline) noexcept {
    if (interrupts_->before_sleep())
      wait_events(std::min(deadline, bus_->next_deadline()));
  }

protected:
  // What the host told of the time, kept for as long as the partition's clock runs. All
  // outlive the object, and need not be made yet.
  guest(exec::executor& loop, vmbus& bus, vmbus_interrupts& interrupts,
        std::optional<host_time>& told) noexcept
      : loop_(&loop), bus_(&bus), interrupts_(&interrupts), told_(&told) {}
  virtual ~guest();
  void set_vp(std::uint32_t vp) noexcept { vp_ = vp; }

  // The machine's events, as io::blocking_event_source has them.
  virtual bool poll_events() noexcept = 0;
  virtual void wait_events(time::instant deadline) noexcept = 0;
  // Empty when there are none.
  virtual lease take_pages(std::size_t count) noexcept = 0;

private:
  friend class device; // it puts itself on the list, and takes itself off
  // One run(): what it was given, and what became of it.
  struct session_state {
    task<void> program;
    io::cancel_source enough = {}; // ends `disconnected`
    // The end, whose frames are taken before the program begins.
    task<void> stopped = {}, left = {};
    task<bool> disconnected = {};
    std::exception_ptr failure = {}; // of a program that did not return
  };
  void prepare(session_state& state);
  task<void> session(session_state& state);
  task<void> join();
  task<void> work(exec::open_scope& beside, session_state& state);
  task<void> stop_devices();
  task<void> leave(session_state& state);
  [[nodiscard]] bool host_silent() const noexcept;
  void tell_failure(std::exception_ptr why) noexcept;

  exec::executor* loop_;
  vmbus* bus_;
  vmbus_interrupts* interrupts_;
  std::optional<host_time>* told_;
  std::optional<time::instant> silent_at_; // when a wait for the host was in vain, if the last was
  device* devices_ = nullptr;              // in the order in which they were made
  device* next_polled_ = nullptr;          // by poll(): its next, which may end meanwhile
  detail::run_end end_;                    // of the present run() or the last one
  std::uint32_t vp_ = 0;
  std::optional<power_wish> granted_;
  bool running_ = false;
};

template <class T>
T guest::run(task<T> program) {
  detail::program_result<T> result;
  session_state state{.program = detail::keep_result(std::move(program), result)};
  prepare(state);
  exec::run(*loop_, session(state), *this);
  constexpr bool takes_wish = std::is_convertible_v<power_wish, T>;
  switch (end_.gives(takes_wish && granted_.has_value())) {
  case detail::run_gives::result:
    return result.take();
  case detail::run_gives::wish:
    if constexpr (takes_wish) {
      tell_failure(std::move(state.failure));
      return *granted_;
    }
    [[fallthrough]];
  case detail::run_gives::failure:
    break;
  }
  std::rethrow_exception(std::move(state.failure));
}

} // namespace vtr::hyperv

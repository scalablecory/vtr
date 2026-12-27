// A virtual machine on Hyper-V, as its program sees it (decision 0265): its loop, the devices
// that the host offers, and memory to share with them.
//
//   vtr::task<void> keep_diary(hv::guest& vm, hv::storvsc& controller) {
//     co_await controller.start(vm.first(hv::scsi_class));
//     ...
//   }
//   vm.run(keep_diary(vm, controller), controller);
//
// `machine` (machine.hpp) is the real one, for an image, and `testing::machine`
// (testing/machine.hpp) is on a simulated host. A program takes a `guest&` and runs on both.
//
// The host may keep memory that it was given and never say that it is done with it. Such memory
// is given to nobody else, so what a program shares need not be static. The machine gets it back
// when it leaves the bus, now or in a later run(); a machine that is destroyed before loses it.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/hyperv/detail/guest_run.hpp>
#include <vtr/hyperv/guest_error.hpp>
#include <vtr/hyperv/time_sync.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::exec {
class open_scope;
}

namespace vtr::hyperv {

class guest;
enum class power_wish : std::uint8_t; // shutdown.hpp

// A device that the host offers, or no device: guest::first's answer, and what a driver's start
// takes.
struct device_place {
  guest* machine;
  std::optional<channel_offer> offer;
};

// The machine. All of it runs on one core. Make it before the devices that take it, so that it is
// destroyed after them: a device calls its machine as it ends.
class guest {
public:
  guest(const guest&) = delete;
  guest& operator=(const guest&) = delete;

  // Joins the host's bus, runs `program` to its end, stops the devices and leaves the bus, on every
  // way out. Then it returns what `program` returned, whatever went wrong after that: ask
  // trouble(). `devices` are those that the program uses, drivers and other event sources; they
  // outlive the call. One that has work of its own (kept_adapter) has it done beside the program.
  // Each one's stop() is called before the program begins too, and once more after the leave: on a
  // device that is not started it does nothing. May be called again. The host may take 100 s over
  // the leave, to flush its disks. It gets one second when the program failed, so that the reason
  // is not held back, or when it was silent a moment ago. What it had no time for, the next run()
  // waits for before it begins. A program that returns a power_wish (shutdown.hpp), or nothing or
  // one, and fails when the host has our yes to a wish, or cannot begin then: run() returns the
  // wish, and trouble() says what failed. The host waits, whatever went wrong here. Throws,
  // otherwise: what left `program`. If the program could not begin, what kept the machine from the
  // bus: vmbus::connect's failures, with `guest_error::bus_silent` for a silent host, and
  // `guest_error::memory_kept` for one that has still not let go of the last run. `out_of_space`
  // without memory for the coroutines; the end's are taken before the program begins.
  template <class T, class... Device>
  T run(task<T> program, Device&... devices);
  // What went wrong as the last run() ended, for the person who runs the program: a static text,
  // or null when nothing did. After `guest_error::memory_kept` the host still has the memory that
  // it was given, which nobody else gets; the next run() asks for it again.
  [[nodiscard]] const char* trouble() const noexcept { return trouble_; }

  [[nodiscard]] exec::executor& loop() noexcept { return *loop_; }
  // The first of the devices of a class (scsi_class, network_class) that the host offers.
  [[nodiscard]] device_place first(const guid& device_class) noexcept {
    return {this, bus_->find_offer(device_class)};
  }
  // Memory for a device: `count` pages, page aligned, which come back with the lease.
  // Throws: `out_of_space` (`guest_error::no_memory`).
  [[nodiscard]] lease pages(std::size_t count);

  // --- for who writes a driver ----------------------------------------------------------
  [[nodiscard]] vmbus& bus() noexcept { return *bus_; }
  [[nodiscard]] vmbus_interrupts& interrupts() noexcept { return *interrupts_; }
  // The number of the one processor that the devices interrupt.
  [[nodiscard]] std::uint32_t vp() const noexcept { return vp_; }
  // Says whether a wait for the host's answer that ends now was in vain: how long run() waits
  // when it leaves depends on it.
  void heard(bool answered) noexcept {
    silent_at_ = answered ? std::nullopt : std::optional(loop_->now());
  }
  // What the host told of the time in this boot, for read_host_time to fill and to read.
  [[nodiscard]] std::optional<host_time>& told_time() noexcept { return *told_; }
  // The wish that the host has our yes to, for shutdown_requested to fill and to read: it is
  // never forgotten, as the host does not say it again.
  [[nodiscard]] std::optional<power_wish>& granted_wish() noexcept { return granted_; }
  // A device whose destructor calls the machine says when it is made and when it is gone, and a
  // machine that is destroyed in between panics.
  void device_made() noexcept { ++devices_; }
  void device_gone() noexcept { --devices_; }

protected:
  // What the host told of the time, kept for as long as the partition's clock runs. All
  // outlive the object, and need not be made yet.
  guest(exec::executor& loop, vmbus& bus, vmbus_interrupts& interrupts,
        std::optional<host_time>& told) noexcept
      : loop_(&loop), bus_(&bus), interrupts_(&interrupts), told_(&told) {}
  ~guest();
  void set_vp(std::uint32_t vp) noexcept { vp_ = vp; }

  // The machine's events, as io::blocking_event_source has them.
  virtual bool poll_events() noexcept = 0;
  virtual void wait_events(time::instant deadline) noexcept = 0;
  // Empty when there are none.
  virtual lease take_pages(std::size_t count) noexcept = 0;

private:
  struct events {
    guest* vm;
    bool poll() noexcept { return vm->poll_events(); }
    void wait(time::instant deadline) noexcept { vm->wait_events(deadline); }
  };
  // One run(): what it was given, and what became of it.
  struct ending {
    task<void> program;
    std::span<detail::guest_device> devices;
    io::cancel_source enough = {};   // ends `leaving`
    task<bool> leaving = {};         // the leave, whose frame is taken before the program begins
    std::exception_ptr failure = {}; // for run() to throw, unless
    bool returned = false;           // the program ended well
  };
  void prepare(ending& end);
  task<void> session(ending& end);
  task<void> work(exec::open_scope& beside, ending& end);
  task<void> join(ending& end);
  [[nodiscard]] bool host_silent(const ending& end) const noexcept;
  void tell_failure(std::exception_ptr why) noexcept;

  exec::executor* loop_;
  vmbus* bus_;
  vmbus_interrupts* interrupts_;
  std::optional<host_time>* told_;
  std::optional<time::instant> silent_at_; // when a wait for the host was in vain, if the last was
  const char* trouble_ = nullptr;
  std::uint32_t vp_ = 0;
  std::uint32_t devices_ = 0; // that are made and not gone
  std::optional<power_wish> granted_;
  bool behind_ = false;  // the host has not said yes to the last leave
  bool unheard_ = false; // though it had time enough, or did not answer anything else either
};

template <class T, class... Device>
T guest::run(task<T> program, Device&... devices) {
  detail::program_result<T> result;
  std::array<detail::guest_device, sizeof...(Device)> all{detail::as_guest_device(devices)...};
  ending end{.program = detail::keep_result(std::move(program), result), .devices = all};
  prepare(end);
  events source{this};
  exec::run(*loop_, session(end), source, *bus_, *interrupts_, devices...);
  if (end.returned)
    return result.take();
  if constexpr (std::is_convertible_v<power_wish, T>)
    if (granted_) {
      tell_failure(std::move(end.failure));
      return *granted_;
    }
  std::rethrow_exception(std::move(end.failure));
}

} // namespace vtr::hyperv

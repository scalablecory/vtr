// "Shut Down" in Hyper-V Manager as the switch of a device: what a board's off() hands out.
//
// It is a device of the machine's (hv::device), so that each time on the bus begins to listen again
// by itself, and a machine without one has nothing of it but a null pointer in its board.
#pragma once

#include <optional>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/hyperv/device.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv::detail {

// What a board ends without knowing what it is, so that only a program that asks for it links it.
class board_part {
public:
  board_part(const board_part&) = delete;
  board_part& operator=(const board_part&) = delete;
  // Destroys it and gives its memory back.
  virtual void end() noexcept = 0;

protected:
  board_part() = default;
  ~board_part() = default;
};

// Made at any time, and ended when the machine is off the bus for good.
class power_button final : public board_part, public device {
public:
  // Null without memory.
  [[nodiscard]] static power_button* make(guest& vm) noexcept {
    alloc::default_pool memory;
    return alloc::create<power_button>(memory, vm);
  }
  void end() noexcept override {
    alloc::default_pool memory;
    alloc::destroy(memory, this);
  }
  explicit power_button(guest& vm) noexcept : device(vm) {} // for make() only
  ~power_button() override { VTR_ASSERT(!listens_); }

  // Requested once the host has our yes to a wish of its.
  [[nodiscard]] io::cancel_token pressed() noexcept { return pressed_.token(); }

  // Listens in the time on the bus that has begun already, until `leave`, unless it does.
  // Throws: `out_of_space`, and may be called again.
  void listen(io::cancel_token leave) {
    if (listens_ || pressed_.requested())
      return;
    if (!start_detached(keep_going(leave), nullptr, "a board's power button"))
      raise<out_of_space>(errc::no_space);
  }

private:
  // How long after a try without memory comes the next.
  static constexpr time::duration retry_pause = time::seconds(10);

  task<void> keep_going(io::cancel_token stop) override {
    listens_ = true;
    while (!stop.requested() && !pressed_.requested()) {
      try {
        const std::optional<power_wish> wish = co_await shutdown_requested(*vm_, stop);
        if (wish)
          pressed_.request_cancel();
        continue;
      } catch (const out_of_space&) {
        // The host's wish waits in its ring, or is not taken, until there is memory to listen.
      }
      (void)co_await vm_->loop().sleep_for(retry_pause, stop);
    }
    listens_ = false;
  }
  bool poll_device() noexcept override { return false; }
  task<void> give_back() override { co_return; }

  io::cancel_source pressed_;
  bool listens_ = false; // keep_going() runs
};

} // namespace vtr::hyperv::detail

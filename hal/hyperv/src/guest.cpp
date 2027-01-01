// The guest layer: a program's time on the bus, and the devices that it has there. guest_clock.cpp
// and guest_storage.cpp have the drivers' calls that take their machine.
//
// The end of a run is one path, whatever ended the program: the devices stop, the bus is left, and
// what a device could not get back before, it gets then, as the host forgets the machine. How long
// each may take is detail::run_end's.
#include <exception>
#include <optional>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/hyperv/device.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/io/within.hpp>

namespace vtr::hyperv {

namespace {
// For how long a wait in vain says that the host is silent. After that it may only have been slow
// once.
constexpr time::duration silence_lasts = time::seconds(5);
} // namespace

// --- a device on its machine's list -------------------------------------------------------
device::device(guest& vm) noexcept : vm_(&vm), link_(&vm.devices_) {
  while (*link_ != nullptr)
    link_ = &(*link_)->next_;
  *link_ = this;
}

device::~device() {
  check_free();
  *link_ = next_;
  if (next_ != nullptr)
    next_->link_ = link_;
  if (vm_->next_polled_ == this)
    vm_->next_polled_ = next_;
}

void device::check_free() const noexcept {
  if (at_work_)
    panic("hyperv: a device is destroyed while run() works with it: end it after run()");
}

void device::expect_stop() {
  if (!last_stop_.valid())
    last_stop_ = give_back();
}

task<void> device::keep_going(io::cancel_token) { return {}; }
bool device::waits_in_vain() const noexcept { return false; }

// --- the machine --------------------------------------------------------------------------
guest::~guest() {
  if (devices_ != nullptr)
    panic("hyperv: a machine is destroyed before its device: make the machine first");
}

lease guest::pages(std::size_t count) {
  lease memory = take_pages(count);
  if (memory.capacity() == 0)
    raise<out_of_space>(guest_error::no_memory);
  return memory;
}

bool guest::poll() noexcept {
  bool any = poll_events();
  any |= bus_->poll();
  any |= interrupts_->poll();
  for (device* each = devices_; each != nullptr; each = next_polled_) {
    next_polled_ = each->next_;
    any |= each->poll_device();
  }
  return any;
}

// Takes the frames of the end, so that a program that failed for lack of memory can still leave.
// What a device's give_back() needs beyond its own may be refused before the leave: then its last
// one, after it, is without need.
void guest::prepare(session_state& state) {
  if (running_)
    panic("hyperv: a machine runs one program at a time: it is on the bus already");
  interrupts_->asks_before_sleep(); // wait() does
  state.stopped = stop_devices();
  state.left = leave(state);
  state.disconnected = bus_->disconnect(state.enough.token());
  for (device* each = devices_; each != nullptr; each = each->next_)
    each->expect_stop();
}

// Throws: vmbus::connect's failures, a silent host's by the name of guest_error.
task<void> guest::join() {
  if (end_.behind()) {
    bool left = false;
    try {
      left = co_await io::within(*loop_, end_.made_up_within(),
                                 [this](io::cancel_token stop) { return bus_->disconnect(stop); });
    } catch (const io_failure&) {
    }
    if (!left) {
      heard(false);
      raise<io_failure>(guest_error::memory_kept);
    }
  }
  // What the last run() could not stop, for lack of memory or of an answer.
  for (device* each = devices_; each != nullptr; each = each->next_) {
    each->at_work_ = true;
    co_await each->give_back();
    each->at_work_ = false;
  }
  try {
    (void)co_await bus_->connect({.vp = vp_});
    co_return;
  } catch (const io_failure& why) {
    if (!why.is(error::host_timeout))
      throw;
  }
  heard(false);
  raise<io_failure>(guest_error::bus_silent);
}

// The program, with the devices' own work beside it.
task<void> guest::work(exec::open_scope& beside, session_state& state) {
  for (device* each = devices_; each != nullptr; each = each->next_)
    if (task<void> own = each->keep_going(beside.token()); own.valid()) {
      each->at_work_ = true;
      beside.start(std::move(own));
    }
  // A conversion boundary, as session() is.
  try {
    co_await std::move(state.program);
    end_.program_returned();
  } catch (...) {
    state.failure = std::current_exception();
  }
  beside.cancel();
}

bool guest::host_silent() const noexcept {
  if (silent_at_ && loop_->now() - *silent_at_ < silence_lasts)
    return true;
  for (const device* each = devices_; each != nullptr; each = each->next_)
    if (each->waits_in_vain())
      return true;
  return false;
}

// Before the leave, as far as there is time for it.
task<void> guest::stop_devices() {
  for (device* each = devices_; each != nullptr && end_.stops_devices(); each = each->next_) {
    each->at_work_ = true;
    try {
      co_await each->give_back();
    } catch (const failure& why) {
      if (why.is(error::host_timeout))
        end_.host_is_silent();
    } catch (...) {
      end_.device_failed();
    }
    each->at_work_ = false;
  }
}

// Leaves the bus, and then has each device take back what the host still had.
task<void> guest::leave(session_state& state) {
  const char* kept = describe(guest_error::memory_kept);
  bool left = false;
  {
    const exec::executor::deadline limit(*loop_, state.enough, loop_->now() + end_.leave_within());
    try {
      left = co_await std::move(state.disconnected);
    } catch (const io_failure& why) {
      if (!why.is(error::host_timeout))
        kept = why.what();
    }
  }
  if (left)
    end_.left();
  else
    end_.not_left(kept);
  for (device* each = devices_; each != nullptr; each = each->next_) {
    task<void> last = std::move(each->last_stop_);
    if (!left || !last.valid())
      continue;
    each->at_work_ = true;
    try {
      co_await std::move(last);
    } catch (const failure&) {
      // No memory for its frames: the device keeps its pages until the next run or its end.
    } catch (...) {
      end_.device_failed();
    }
    each->at_work_ = false;
  }
}

// From the join to the leave. Nothing leaves it. A conversion boundary (decision 0096 item 17), as
// a scope's is: the machine is put in order before a failure goes on, from run().
task<void> guest::session(session_state& state) {
  running_ = true;
  silent_at_.reset();
  end_.begin();
  try {
    co_await join();
    co_await exec::with_scope([&](exec::open_scope& beside) { return work(beside, state); });
  } catch (...) {
    if (end_.returned())
      end_.device_failed();
    else if (!state.failure)
      state.failure = std::current_exception();
  }
  for (device* each = devices_; each != nullptr; each = each->next_)
    each->at_work_ = false; // it was in vain, or its own work has ended with the scope
  if (host_silent())
    end_.host_is_silent();
  co_await std::move(state.stopped);
  co_await std::move(state.left);
  running_ = false;
}

task<void> guest::on_bus(task<void> program) {
  session_state state{.program = std::move(program)};
  prepare(state);
  co_await session(state);
  if (state.failure)
    std::rethrow_exception(std::move(state.failure));
}

// The text of what ended the program, for trouble(): run() returns the wish instead.
void guest::tell_failure(std::exception_ptr why) noexcept {
  end_.program_failed(describe(guest_error::program_failed));
  try {
    std::rethrow_exception(std::move(why));
  } catch (const failure& known) {
    end_.program_failed(known.what());
  } catch (...) {
    // It has no text that outlives it.
  }
}

} // namespace vtr::hyperv

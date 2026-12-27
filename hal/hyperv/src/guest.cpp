// The guest layer: a program's time on the bus. guest_clock.cpp and guest_storage.cpp have the
// drivers' calls that take their machine.
//
// The end of a run is one path, whatever ended the program: the devices stop, the bus is left, and
// what a device could not get back before, it gets then, as the host forgets the machine. Where
// the host is known to be silent, only the leave is waited for, and for a second.
#include <algorithm>
#include <exception>
#include <optional>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/io/within.hpp>

namespace vtr::hyperv {

namespace {

// How long a host that is silent may take to let this machine go.
constexpr time::duration hurried_leave = time::seconds(1);
// And one that is not. The bus's own bound comes first (vmbus_config::unload_timeout).
constexpr time::duration whole_leave = time::seconds(200);
// For how long a wait in vain says that it is silent. After that it may only have been slow once.
constexpr time::duration silence_lasts = time::seconds(5);

} // namespace

guest::~guest() {
  if (devices_ != 0)
    panic("hyperv: a machine is destroyed before its device: make the machine first");
}

lease guest::pages(std::size_t count) {
  lease memory = take_pages(count);
  if (memory.capacity() == 0)
    raise<out_of_space>(guest_error::no_memory);
  return memory;
}

// Takes the frames of the end, so that a program that failed for lack of memory can still leave.
// A device's stop() may want more of its own: where it is refused them the leave comes first, and
// `last_stop` after it.
void guest::prepare(ending& end) {
  end.leaving = bus_->disconnect(end.enough.token());
  for (detail::guest_device& each : end.devices)
    if (each.stop != nullptr)
      each.last_stop = each.stop(each.device);
}

// Throws: vmbus::connect's failures, a silent host's by the name of guest_error.
task<void> guest::join(ending& end) {
  if (behind_) {
    bool left = false;
    try {
      left = co_await io::within(*loop_, unheard_ ? hurried_leave : whole_leave,
                                 [this](io::cancel_token stop) { return bus_->disconnect(stop); });
    } catch (const io_failure&) {
    }
    if (!left) {
      heard(false);
      raise<io_failure>(guest_error::memory_kept);
    }
    behind_ = false;
  }
  // What the last run() could not stop, for lack of memory or of an answer.
  for (const detail::guest_device& each : end.devices)
    if (each.stop != nullptr)
      co_await each.stop(each.device);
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
task<void> guest::work(exec::open_scope& beside, ending& end) {
  for (const detail::guest_device& each : end.devices)
    if (each.keep != nullptr)
      beside.start(each.keep(each.device, beside.token()));
  // A conversion boundary, as session() is.
  try {
    co_await std::move(end.program);
    end.returned = true;
  } catch (...) {
    end.failure = std::current_exception();
  }
  beside.cancel();
}

bool guest::host_silent(const ending& end) const noexcept {
  return (silent_at_ && loop_->now() - *silent_at_ < silence_lasts) ||
         std::ranges::any_of(end.devices, [](const detail::guest_device& each) noexcept {
           return each.silent != nullptr && each.silent(each.device);
         });
}

// From the join to the leave. Nothing leaves it. A conversion boundary (decision 0096 item 17), as
// a scope's is: the machine is put in order before a failure goes on, from run().
task<void> guest::session(ending& end) {
  silent_at_.reset();
  trouble_ = nullptr;
  try {
    co_await join(end);
    co_await exec::with_scope([&](exec::open_scope& beside) { return work(beside, end); });
  } catch (...) {
    if (end.returned)
      trouble_ = describe(guest_error::device_failed);
    else if (!end.failure)
      end.failure = std::current_exception();
  }

  bool silent = host_silent(end);
  for (const detail::guest_device& each : end.devices) {
    if (!end.returned || silent)
      break;
    if (each.stop == nullptr)
      continue;
    try {
      co_await each.stop(each.device);
    } catch (const failure& why) {
      silent = why.is(error::host_timeout);
    } catch (...) {
      trouble_ = describe(guest_error::device_failed);
    }
  }
  const bool hurry = !end.returned || silent;

  const char* kept = describe(guest_error::memory_kept);
  bool left = false;
  {
    std::optional<exec::executor::deadline> limit;
    if (hurry)
      limit.emplace(*loop_, end.enough, loop_->now() + hurried_leave);
    try {
      left = co_await std::move(end.leaving);
    } catch (const io_failure& why) {
      if (!why.is(error::host_timeout))
        kept = why.what();
    }
  }
  behind_ = !left;
  unheard_ = silent || !hurry; // or the host had only a second, and may need more
  if (!left) {
    trouble_ = kept;
    co_return;
  }
  for (detail::guest_device& each : end.devices)
    if (each.last_stop.valid()) {
      try {
        co_await std::move(each.last_stop);
      } catch (const failure&) {
        // No memory for its frames: the device keeps its pages until the next run or its end.
      } catch (...) {
        trouble_ = describe(guest_error::device_failed);
      }
    }
}

// The text of what ended the program, for trouble(): run() returns the wish instead.
void guest::tell_failure(std::exception_ptr why) noexcept {
  trouble_ = describe(guest_error::program_failed);
  try {
    std::rethrow_exception(std::move(why));
  } catch (const failure& known) {
    trouble_ = known.what();
  } catch (...) {
    // It has no text that outlives it.
  }
}

} // namespace vtr::hyperv

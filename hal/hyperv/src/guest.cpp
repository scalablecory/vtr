// The guest layer: a program's time on the bus. guest_clock.cpp and guest_storage.cpp have the
// drivers' calls that take their machine.
#include <exception>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/io/within.hpp>

namespace vtr::hyperv {

namespace {

// How long a host that has just been silent may take to let this machine go.
constexpr time::duration hurried_leave = time::seconds(1);

// Whether a failure is a wait for the host that was in vain.
bool in_vain(const failure& why) noexcept {
  return why.is(error::host_timeout) || (why.domain() == &guest_errors && why.is(errc::timed_out));
}

// Runs `step`, and keeps what leaves it, unless something was kept before. A conversion boundary
// (decision 0096 item 17), as a scope's is: the machine is put in order before the failure goes on.
// `out_silent` is set when it was the host that did not answer.
task<void> guarded(task<void> step, std::exception_ptr& kept, bool& out_silent) {
  std::exception_ptr failure;
  try {
    co_await std::move(step);
  } catch (const vtr::failure& why) {
    out_silent = out_silent || in_vain(why);
    failure = std::current_exception();
  } catch (...) {
    failure = std::current_exception();
  }
  if (!kept)
    kept = std::move(failure);
}

} // namespace

lease guest::pages(std::size_t count) {
  lease memory = take_pages(count);
  if (memory.capacity() == 0)
    raise<out_of_space>(guest_error::no_memory);
  return memory;
}

// Throws: vmbus::connect's failures, a silent host's by the name of guest_error.
task<void> guest::join() {
  try {
    (void)co_await bus_->connect({.vp = vp_});
    co_return;
  } catch (const io_failure& why) {
    if (!why.is(error::host_timeout))
      throw;
  }
  raise<io_failure>(guest_error::bus_silent);
}

// Off the bus: all memory is the machine's again.
// Throws: `io_failure` (`guest_error::memory_kept`) if the host does not say so.
task<void> guest::leave(bool hurry) {
  bool left = false;
  try {
    if (hurry)
      left = co_await io::within(*loop_, hurried_leave,
                                 [this](io::cancel_token stop) { return bus_->disconnect(stop); });
    else
      left = co_await bus_->disconnect();
  } catch (const io_failure& why) {
    if (!why.is(error::host_timeout))
      throw;
  }
  if (!left)
    raise<io_failure>(guest_error::memory_kept);
}

// The program, with the devices' own work beside it. Its failure is kept here, so that none of
// theirs can take its place.
task<void> guest::work(exec::open_scope& beside, ending& end) {
  for (const detail::guest_device& each : end.devices)
    if (each.keep != nullptr)
      beside.start(each.keep(each.device, beside.token()));
  co_await guarded(std::move(end.program), end.failure, end.silent);
  beside.cancel();
}

task<void> guest::join_and_work(ending& end) {
  co_await join();
  co_await exec::with_scope([&](exec::open_scope& beside) { return work(beside, end); });
}

// The program between the join and the leave. The failure is thrown by run().
task<void> guest::session(ending& end) {
  silent_ = false;
  co_await guarded(join_and_work(end), end.failure, end.silent);
  bool silent = end.silent || silent_;
  for (const detail::guest_device& each : end.devices)
    silent = silent || (each.silent != nullptr && each.silent(each.device));

  // Each device would wait for a silent host again. So the host is asked for everything at once
  // then, and the devices give back what they have only if it answers.
  if (silent) {
    std::exception_ptr refused;
    co_await guarded(leave(true), refused, silent);
    if (refused) {
      if (!end.failure)
        end.failure = std::move(refused);
      co_return;
    }
  }
  bool kept = false;
  for (const detail::guest_device& each : end.devices)
    if (each.stop != nullptr)
      co_await guarded(each.stop(each.device), end.failure, kept);
  if (!silent)
    co_await guarded(leave(kept), end.failure, kept);
}

} // namespace vtr::hyperv

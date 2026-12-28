// A timer that no program waits for, for a library that gives something back after a pause, as
// a client that closes the connections that it kept (vtr/web/client.hpp):
//
//   exec::quiet_timer tidy_{ex, this, [](void* own) noexcept {
//                             static_cast<pantry*>(own)->throw_out_the_old();
//                           }};
//   ...
//   tidy_.arm(ex.now() + time::seconds(90));
//
// `exec::run` and `net::run` return when nothing runs, sleeps or is due any more. Every other
// timer holds them, and this one does not. One that is still armed when they return
//
// - is disarmed when it goes, whether the loop runs then or not;
// - fires in the next run of the same executor, if it is still there and due by then;
// - and otherwise never fires. An executor that goes while one is armed panics, as with any
//   timer: what has a quiet_timer goes before the executor.
//
// While the loop runs it wakes the machine as every timer does.
#pragma once

#include <vtr/exec/executor.hpp>
#include <vtr/time/time.hpp>

namespace vtr::exec {

// One such timer, a member of what it tidies up.
class quiet_timer : timer {
public:
  using lives_on_network = void; // as its executor may: net::needs_network

  // `when_due(owner)` is called from the loop. It resumes no coroutine of the program's, and
  // may arm the timer again or destroy it.
  quiet_timer(executor& ex, void* owner, void (*when_due)(void* owner) noexcept) noexcept
      : ex_(&ex), owner_(owner), when_due_(when_due) {
    on_fire = &fired;
  }
  ~quiet_timer() { disarm(); }

  // Due at `deadline`, in place of an earlier choice. It cannot fail.
  void arm(time::instant deadline) noexcept {
    disarm();
    ex_->arm(*this, deadline);
    ex_->timers_.leave_out_one();
  }
  void disarm() noexcept {
    if (!armed())
      return;
    ex_->timers_.count_one_again();
    ex_->disarm(*this);
  }
  using timer::armed;
  using timer::when; // that it is due at, while it is armed

private:
  static void fired(timer* self) noexcept {
    auto* const own = static_cast<quiet_timer*>(self);
    own->ex_->timers_.count_one_again(); // popping it took it from the count
    own->when_due_(own->owner_);
  }

  executor* ex_;
  void* owner_;
  void (*when_due_)(void*) noexcept;
};

} // namespace vtr::exec

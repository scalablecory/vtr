// The bookkeeping every host-controller driver shares (host.hpp's rules): transfers wait in
// submission order, at most one runs per pipe, cancellation is recorded and acted on at
// poll, and completions are delivered from poll, never inline from submit.
//
// A controller calls submit() from its own submit, next() when it has a channel free,
// finish() when the hardware is done with a transfer (or will never start it), and
// deliver() from its poll.
//
// `untouched` (host.hpp) is true while a transfer waits and false once next() returned it;
// the controller sets it again before finish() when it knows that the device took nothing.
#pragma once

#include <cstddef>
#include <type_traits>
#include <vtr/core/intrusive.hpp>
#include <vtr/usb/host.hpp>

namespace vtr::usb {

class transfer_queue {
public:
  transfer_queue() noexcept = default;
  transfer_queue(const transfer_queue&) = delete;
  transfer_queue& operator=(const transfer_queue&) = delete;
  ~transfer_queue() { VTR_ASSERT(pending_.empty() && done_.empty()); }

  void submit(transfer& t) noexcept {
    t.status = std::size_t{0};
    t.stage = 0;
    t.requested = 0;
    t.holds_pipe = false;
    t.untouched = true;
    t.cancel_requested = t.token.requested();
    t.cancel_reg.self = &t;
    if (!t.cancel_requested)
      t.token.register_callback(t.cancel_reg, [](io::cancel_registration* r) noexcept {
        static_cast<transfer::cancel_hook*>(r)->self->cancel_requested = true;
      });
    pending_.push_back(t);
  }

  // What next() takes by default: any transfer, at no cost.
  struct any_transfer {};
  // The first waiting transfer whose pipe is free and that `may_run` lets go, taken off the
  // queue with its pipe marked busy; nullptr if none. Canceled waiting transfers are finished
  // on the way. `may_run` is asked about transfers with a pipe only.
  template <class MayRun = any_transfer>
  transfer* next(MayRun may_run = {}) noexcept {
    transfer* found = nullptr;
    pending_.for_each([&](transfer& t) {
      if (found != nullptr)
        return;
      if (t.cancel_requested) {
        intrusive_list<transfer>::erase(t);
        complete(t, std::unexpected(io::error::canceled));
        return;
      }
      if (t.p == nullptr) {
        intrusive_list<transfer>::erase(t);
        complete(t, std::unexpected(io::error::invalid_argument));
        return;
      }
      if (t.p->busy)
        return;
      if constexpr (!std::is_same_v<MayRun, any_transfer>)
        if (!may_run(t))
          return;
      intrusive_list<transfer>::erase(t);
      t.p->busy = t.holds_pipe = true;
      t.untouched = false;
      found = &t;
    });
    return found;
  }
  // Waiting transfers that were canceled, finished now (the controller calls this from
  // poll when it has no channel free, so they do not wait behind running ones).
  bool reap_canceled() noexcept {
    bool any = false;
    pending_.for_each([&](transfer& t) {
      if (t.cancel_requested) {
        intrusive_list<transfer>::erase(t);
        complete(t, std::unexpected(io::error::canceled));
        any = true;
      }
    });
    return any;
  }

  // A transfer next() returned is over, and completes at deliver(). Its pipe is free now if
  // it succeeded, and once its on_complete has run if it failed.
  void finish(transfer& t, io::result<std::size_t> r) noexcept {
    if (r)
      free_pipe(t);
    complete(t, std::move(r));
  }
  // Every waiting transfer finished with `e` (the controller shut down).
  void fail_pending(io::error e) noexcept {
    while (transfer* t = pending_.pop_front())
      complete(*t, std::unexpected(e));
  }

  // Calls each finished transfer's on_complete, in order; true if any.
  bool deliver() noexcept {
    bool any = false;
    while (transfer* t = done_.pop_front()) {
      any = true;
      free_pipe(*t); // before the callback, which may end the transfer's life: next() is not
                     // called until it returns
      t->on_complete(*t);
    }
    return any;
  }

  [[nodiscard]] bool idle() const noexcept { return pending_.empty() && done_.empty(); }
  [[nodiscard]] bool waiting() const noexcept { return !pending_.empty(); }

private:
  static void free_pipe(transfer& t) noexcept {
    if (t.holds_pipe)
      t.p->busy = t.holds_pipe = false;
  }
  void complete(transfer& t, io::result<std::size_t> r) noexcept {
    t.cancel_reg.unregister();
    t.status = std::move(r);
    done_.push_back(t);
  }
  intrusive_list<transfer> pending_;
  intrusive_list<transfer> done_;
};

} // namespace vtr::usb

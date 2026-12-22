// Coroutines waiting for a condition on state that one event source changes: the source
// changes it and calls wake(), which resumes, through the executor, those whose condition
// holds. A wait ends at the latest at its deadline or when its token is canceled. One core.
#pragma once

#include <coroutine>
#include <cstdint>
#include <utility>
#include <vtr/core/intrusive.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv {

// How a wait on the host ended: what it waited for came, its deadline did, or its token was
// canceled.
enum class wait_outcome : std::uint8_t { ready, timed_out, canceled };

} // namespace vtr::hyperv

namespace vtr::hyperv::detail {

struct condition_hook : list_hook {};

// One suspended coroutine. Its timer, its token and wake() each may end it, once.
struct condition_waiter : condition_hook {
  struct timer_type : exec::timer {
    condition_waiter* owner = nullptr;
  };
  struct cancel_type : io::cancel_registration {
    condition_waiter* owner = nullptr;
  };
  explicit condition_waiter(exec::executor& executor) noexcept : ex(&executor) {
    timeout.owner = cancel.owner = this;
  }
  exec::executor* ex;
  exec::schedule_node node;
  timer_type timeout;
  cancel_type cancel;
  bool (*holds)(condition_waiter&) noexcept = nullptr;
  wait_outcome end = wait_outcome::ready;

  void finish(wait_outcome why) noexcept {
    intrusive_list<condition_waiter, condition_hook>::erase(*this);
    ex->disarm(timeout);
    cancel.unregister();
    end = why;
    ex->post(node);
  }
};

class condition_list {
public:
  // Ends every wait whose condition holds. After any change to what the conditions read.
  void wake() noexcept {
    waiters_.for_each([](condition_waiter& each) {
      if (each.holds(each))
        each.finish(wait_outcome::ready);
    });
  }
  [[nodiscard]] bool empty() const noexcept { return waiters_.empty(); }

  template <class Condition>
  class awaiter : condition_waiter {
  public:
    awaiter(condition_list& list, exec::executor& executor, Condition condition,
            time::instant deadline, io::cancel_token token) noexcept
        : condition_waiter(executor), list_(&list), condition_(std::move(condition)),
          deadline_(deadline), token_(token) {
      holds = [](condition_waiter& self) noexcept {
        return static_cast<awaiter&>(self).condition_();
      };
    }
    awaiter(const awaiter&) = delete;
    awaiter& operator=(const awaiter&) = delete;
    ~awaiter() {
      if (linked()) { // destroyed while suspended
        intrusive_list<condition_waiter, condition_hook>::erase(*this);
        ex->disarm(timeout);
      }
      ex->unpost(node);
    }
    // The condition first: what already happened is not undone by a token or a deadline.
    bool await_ready() noexcept {
      if (condition_())
        return true;
      if (token_.requested())
        end = wait_outcome::canceled;
      else if (deadline_ <= ex->now())
        end = wait_outcome::timed_out;
      else
        return false;
      return true;
    }
    void await_suspend(std::coroutine_handle<> handle) noexcept {
      node.handle = handle;
      list_->waiters_.push_back(*this);
      timeout.on_fire = [](exec::timer* timer) noexcept {
        static_cast<timer_type*>(timer)->owner->finish(wait_outcome::timed_out);
      };
      if (deadline_ != time::instant::max())
        ex->arm(timeout, deadline_);
      token_.register_callback(cancel, [](io::cancel_registration* registration) noexcept {
        static_cast<cancel_type*>(registration)->owner->finish(wait_outcome::canceled);
      });
    }
    wait_outcome await_resume() const noexcept { return end; }

  private:
    condition_list* list_;
    Condition condition_;
    time::instant deadline_;
    io::cancel_token token_;
  };

  // Suspends until `condition()`, a noexcept predicate, holds.
  template <class Condition>
  [[nodiscard]] awaiter<Condition> until(exec::executor& executor, Condition condition,
                                         time::instant deadline, io::cancel_token token) noexcept {
    static_assert(noexcept(condition()));
    return {*this, executor, std::move(condition), deadline, token};
  }

private:
  intrusive_list<condition_waiter, condition_hook> waiters_;
};

} // namespace vtr::hyperv::detail

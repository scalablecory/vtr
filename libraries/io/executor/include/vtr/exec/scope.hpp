// New code calls exec::with_scope (vtr/exec/with_scope.hpp), which cannot be left with a task
// running. This older form is for a scope that is a member of an object, and lives longer than
// one await.
//
// Structured concurrency: a task_scope owns a group of child tasks. join() waits for all of
// them; cancel() requests cancellation through the scope's token, which children receive
// explicitly. A scope must be joined before it is destroyed (asserted). Children are not
// counted in the executor's stats().live_tasks, so exec::drain() does not wait for them;
// a scope is joined, not drained (drain covers them only through a spawned owner, which
// joins before it ends).
//
// A child that throws (decision 0096 item 16): the first exception is kept and the scope
// requests cancellation, so its other children see the token requested and end early;
// join still waits until every child has ended (cancellation is not reclamation), then
// rethrows that first exception. Each later exception is counted in failures_dropped()
// and released at once, so a scope holds at most one exception.
// The token stays requested after a failure: a child spawned later sees it.
#pragma once

#include <exception>
#include <utility>
#include <vtr/exec/executor.hpp>

namespace vtr::exec {

class task_scope {
public:
  using lives_on_network = void; // as its executor may: net::needs_network
  explicit task_scope(executor& ex) noexcept : ex_(&ex) {}
  task_scope(const task_scope&) = delete;
  task_scope& operator=(const task_scope&) = delete;
  ~task_scope() {
    VTR_ASSERT(live_ == 0);
    ex_->unpost(joiner_); // the joiner's frame went away after the last child ended
  }

  [[nodiscard]] io::cancel_token token() noexcept { return cancel_.token(); }
  void cancel() noexcept { cancel_.request_cancel(); }
  [[nodiscard]] std::size_t live() const noexcept { return live_; }
  // Exceptions from children after the first, released unseen (the header comment).
  [[nodiscard]] std::size_t failures_dropped() const noexcept { return failures_dropped_; }

  // Starts a child now (runs until its first suspension). False when its starter's frame
  // was refused (out of memory): the child is destroyed unstarted, as if it had ended.
  bool spawn(task<void> t) noexcept {
    // The last child may have posted the joiner, which has not run yet: with a child live
    // again, join is not done, so take the post back (the child's end posts it again).
    ex_->unpost(joiner_);
    ++live_;
    if (start_detached(std::move(t), &hook_)) [[likely]]
      return true;
    child_done(&hook_);
    return false;
  }

  struct join_awaiter {
    task_scope* s;
    bool suspended = false;
    join_awaiter(task_scope* scope) noexcept : s(scope) {}
    join_awaiter(const join_awaiter&) = delete;
    join_awaiter& operator=(const join_awaiter&) = delete;
    // Destroyed while suspended (its coroutine's frame destroyed): no child may resume
    // the dead frame.
    ~join_awaiter() {
      if (suspended) {
        s->ex_->unpost(s->joiner_);
        s->joiner_.handle = {};
      }
    }
    bool await_ready() const noexcept { return s->live_ == 0; }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      VTR_ASSERT(!s->joiner_.handle);
      s->joiner_.handle = h;
      suspended = true;
    }
    // Throws: the first exception a child let escape since the last join, rethrown.
    void await_resume() {
      VTR_ASSERT(s->live_ == 0);
      s->joiner_.handle = {};
      suspended = false;
      if (s->failure_)
        std::rethrow_exception(std::exchange(s->failure_, nullptr));
    }
  };
  // Waits until no child is live. Throws: the first exception a child let escape.
  join_awaiter join() noexcept { return {this}; }

private:
  struct hook_t : detached_hook {
    task_scope* s;
  };
  static void child_done(detached_hook* h) noexcept {
    task_scope* s = static_cast<hook_t*>(h)->s;
    if (--s->live_ == 0 && s->joiner_.handle && !s->joiner_.queued())
      s->ex_->post(s->joiner_); // resumed by the executor, not inside the child's frame
  }
  static void child_failed(detached_hook* h, std::exception_ptr failure) noexcept {
    task_scope* s = static_cast<hook_t*>(h)->s;
    if (s->failure_) {
      ++s->failures_dropped_; // `failure` is released on return
      return;
    }
    s->failure_ = std::move(failure);
    s->cancel_.request_cancel(); // callbacks post their waiters; none resumes inline
  }
  executor* ex_;
  io::cancel_source cancel_;
  std::size_t live_ = 0;
  std::exception_ptr failure_;       // the first child's exception, until join rethrows it
  std::size_t failures_dropped_ = 0; // later children's exceptions, counted and released
  schedule_node joiner_{};
  hook_t hook_{{&child_done, &child_failed}, this};
};

} // namespace vtr::exec

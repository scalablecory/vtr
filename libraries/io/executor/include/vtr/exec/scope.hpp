// Structured concurrency: a task_scope owns a group of child tasks. join() waits for all of
// them; cancel() requests cancellation through the scope's token, which children receive
// explicitly. A scope must be joined before it is destroyed (asserted). Children are not
// counted in the executor's stats().live_tasks, so exec::drain() does not wait for them;
// a scope is joined, not drained (drain covers them only through a spawned owner, which
// joins before it ends).
#pragma once

#include <vtr/exec/executor.hpp>

namespace vtr::exec {

class task_scope {
public:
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

  // Starts a child now (runs until its first suspension).
  void spawn(task<void> t) noexcept {
    // The last child may have posted the joiner, which has not run yet: with a child live
    // again, join is not done, so take the post back (the child's end posts it again).
    ex_->unpost(joiner_);
    ++live_;
    start_detached(std::move(t), &hook_);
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
    void await_resume() noexcept {
      VTR_ASSERT(s->live_ == 0);
      s->joiner_.handle = {};
      suspended = false;
    }
  };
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
  executor* ex_;
  io::cancel_source cancel_;
  std::size_t live_ = 0;
  schedule_node joiner_{};
  hook_t hook_{{&child_done}, this};
};

} // namespace vtr::exec

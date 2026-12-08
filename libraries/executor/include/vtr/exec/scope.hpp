// Structured concurrency: a task_scope owns a group of child tasks. join() waits for all of
// them; cancel() requests cancellation through the scope's token, which children receive
// explicitly. A scope must be joined before it is destroyed (asserted).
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
    ++live_;
    start_detached(std::move(t), &hook_);
  }

  struct join_awaiter {
    task_scope* s;
    bool await_ready() const noexcept { return s->live_ == 0; }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      VTR_ASSERT(!s->joiner_.handle);
      s->joiner_.handle = h;
    }
    void await_resume() noexcept { s->joiner_.handle = {}; }
  };
  join_awaiter join() noexcept { return {this}; }

private:
  struct hook_t : detached_hook {
    task_scope* s;
  };
  static void child_done(detached_hook* h) noexcept {
    task_scope* s = static_cast<hook_t*>(h)->s;
    if (--s->live_ == 0 && s->joiner_.handle)
      s->ex_->post(s->joiner_); // resumed by the executor, not inside the child's frame
  }
  executor* ex_;
  io::cancel_source cancel_;
  std::size_t live_ = 0;
  schedule_node joiner_{};
  hook_t hook_{{&child_done}, this};
};

} // namespace vtr::exec

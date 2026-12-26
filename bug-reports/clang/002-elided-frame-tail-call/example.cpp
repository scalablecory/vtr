// Expected exit status: 42.
#include <coroutine>

struct task {
  struct promise_type {
    task get_return_object() { return {std::coroutine_handle<promise_type>::from_promise(*this)}; }
    std::suspend_always initial_suspend() { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() {}
    void unhandled_exception() {}
  };
  std::coroutine_handle<promise_type> frame;
};

std::coroutine_handle<> waiting;

struct suspend {
  bool await_ready() { return false; }
  void await_suspend(std::coroutine_handle<> h) { waiting = h; }
  void await_resume() {}
};

task coroutine() { co_await suspend{}; }

[[gnu::noinline]] void resume_waiting() { waiting.resume(); }

int main() {
  task t = coroutine();
  t.frame.resume(); // up to the co_await
  resume_waiting(); // to the end
  bool done = t.frame.done();
  t.frame.destroy();
  return done ? 42 : 1;
}

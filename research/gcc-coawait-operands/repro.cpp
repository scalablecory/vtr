// GCC 13 and 14 miscompile a co_await combined with another operand by &&, ||, ?: or a
// comma, and a co_await in a loop condition (gcc-coawait-operands.md). No vtr headers: a
// minimal lazy task with symmetric transfer.
//
//   /usr/bin/g++-14 -std=c++20 -O0 research/gcc-coawait-operands/repro.cpp -o repro && ./repro
//   /usr/bin/clang++-20 -std=c++20 -O0 research/gcc-coawait-operands/repro.cpp -o repro && ./repro
//
// Each line prints "ok" or "WRONG"; the exit status counts the WRONG lines. Same result at
// -O0, -Og and -O2, and under -fsanitize=address,undefined (which reports nothing).
#include <coroutine>
#include <cstdio>
#include <utility>

int value = 0; // what the awaited coroutine changes
int reads = 0; // calls of read()
int made = 0;  // coroutines created
struct box {   // an object of class type, built after the await
  int v;
};
box read() {
  ++reads;
  return {value};
}
bool check(box b) { return b.v == 1; } // a class-type argument, by value

struct task {
  struct promise_type {
    std::coroutine_handle<> cont = std::noop_coroutine();
    bool v = false;
    task get_return_object() {
      ++made;
      return task{std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_always initial_suspend() noexcept { return {}; }
    struct fin {
      bool await_ready() noexcept { return false; }
      std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> h) noexcept {
        return h.promise().cont;
      }
      void await_resume() noexcept {}
    };
    fin final_suspend() noexcept { return {}; }
    void return_value(bool b) { v = b; }
    void unhandled_exception() {}
  };
  explicit task(std::coroutine_handle<promise_type> h) : h(h) {}
  task(task&& o) noexcept : h(std::exchange(o.h, {})) {}
  ~task() {
    if (h)
      h.destroy();
  }
  bool await_ready() noexcept { return false; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> c) noexcept {
    h.promise().cont = c;
    return h;
  }
  bool await_resume() noexcept { return h.promise().v; }
  std::coroutine_handle<promise_type> h;
};

// Sets value to 1, then returns `r`.
task set(bool r) {
  value = 1;
  co_return r;
}

int fails = 0;
void expect(const char* what, bool good) {
  std::printf("%-52s %s\n", what, good ? "ok" : "WRONG");
  fails += !good;
}
void reset() { value = 0, reads = 0, made = 0; }

task run() {
  // An operand after the await that builds a class-type object sees the state from
  // before the await: GCC builds the object first.
  reset();
  expect("co_await t && read().v == 1", co_await set(true) && read().v == 1);
  reset();
  expect("co_await t || check(read())", co_await set(false) || check(read()));
  reset();
  expect("co_await t ? check(read()) : false", co_await set(true) ? check(read()) : false);
  reset();
  expect("(co_await t, check(read()))", (co_await set(true), check(read())));
  reset();
  expect("co_await t && co_await set(check(read()))",
         co_await set(true) && co_await set(check(read())));
  // ... and builds it when the operator short-circuits.
  reset();
  const bool r = co_await set(false) && read().v == 1;
  expect("co_await f && read(): read() not called", !r && reads == 0);
  // Scalars only after the await: correct.
  reset();
  expect("co_await t && value == 1", co_await set(true) && value == 1);
  // Awaited into a local first: correct.
  reset();
  const bool local = co_await set(true);
  expect("local && check(read())", local && check(read()));
  // An if whose await is the last operand short-circuits: correct.
  reset();
  bool no = false;
  if (no && co_await set(true))
    no = true;
  expect("if (f && co_await t): t not created", made == 0);
  // A loop condition awaits every operand, short-circuit ignored.
  reset();
  while (no && co_await set(true))
    break;
  expect("while (f && co_await t): t not created", made == 0);
  reset();
  for (; no && co_await set(true);)
    break;
  expect("for (; f && co_await t;): t not created", made == 0);
  reset();
  while (co_await set(false) && co_await set(true))
    break;
  expect("while (co_await f && co_await t): one created", made == 1);
  co_return true;
}

int main() {
  task t = run();
  t.h.resume();
  return fails;
}

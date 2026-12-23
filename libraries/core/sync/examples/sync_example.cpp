// sync: coroutine synchronization on one executor. A producer and a consumer share a
// bounded channel; an event tells the producer the consumer is ready. Nothing blocks a
// thread: a task waiting on a full channel or an unset event is suspended.
#include <chrono>
#include <cstdio>
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/sync/sync.hpp>

namespace {
struct real_clock {
  vtr::time::instant now() const noexcept {
    const auto since_start = std::chrono::steady_clock::now().time_since_epoch();
    return vtr::time::instant{std::chrono::nanoseconds(since_start).count()};
  }
};
struct no_io { // nothing external to wait for: the loop ends when the tasks do
  bool poll() noexcept { return false; }
  void wait(vtr::time::instant) noexcept {}
};

vtr::task<void> producer(vtr::sync::event& ready, vtr::sync::channel<int, 2>& ch) {
  (void)co_await ready.wait();
  for (int i = 1; i <= 5; ++i)
    (void)co_await ch.send(i); // suspends while the channel holds two
  ch.close();
}

vtr::task<void> consumer(vtr::sync::event& ready, vtr::sync::channel<int, 2>& ch, int& sum) {
  ready.set();
  while (auto v = co_await ch.receive())
    sum += *v;
}

vtr::task<void> app(vtr::exec::executor& ex, int& sum) {
  vtr::sync::event ready(ex);
  vtr::sync::channel<int, 2> ch(ex);
  vtr::exec::task_scope s(ex);
  s.spawn(producer(ready, ch));
  s.spawn(consumer(ready, ch, sum));
  co_await s.join();
}
} // namespace

int main() {
  real_clock c;
  no_io io;
  vtr::exec::executor ex{vtr::time::clock_ref(c)};
  int sum = 0;
  vtr::exec::run(ex, app(ex, sum), io);
  std::printf("received sum %d\n", sum);
  return sum == 15 ? 0 : 1;
}

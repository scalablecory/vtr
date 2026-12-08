// Several concurrent tasks with timers, channels and cancellation, run deterministically
// under simulation (phase 2 exit criterion).
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/testing/testing.hpp>

#include <coroutine>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::time;

namespace {
struct env {
  explicit env(std::uint64_t seed = 1) : w(seed) {}
  sim::world w;
  sim::virtual_clock clock{w};
  exec::fixed_executor<64> ex{time::clock_ref(clock)};
};

task<void> producer(exec::executor& ex, sync::channel<int, 4>& ch, sim::world& w, int base, int n) {
  for (int i = 0; i < n; ++i) {
    co_await ex.sleep_for(microseconds(static_cast<std::int64_t>(1 + w.random().below(500))));
    auto r = co_await ch.send(base + i);
    VTR_ASSERT(r.has_value());
    w.trace("send", static_cast<std::uint64_t>(base + i));
  }
}

task<void> consumer(exec::executor& ex, sync::channel<int, 4>& ch, sim::world& w,
                    std::vector<int>& got) {
  while (auto v = co_await ch.receive()) {
    got.push_back(*v);
    w.trace("recv", static_cast<std::uint64_t>(*v));
    co_await ex.sleep_for(microseconds(static_cast<std::int64_t>(w.random().below(300))));
  }
}

task<void> pipeline(exec::executor& ex, sim::world& w, std::vector<int>& got) {
  sync::channel<int, 4> ch(ex);
  exec::task_scope producers(ex);
  exec::task_scope consumers(ex);
  consumers.spawn(consumer(ex, ch, w, got));
  producers.spawn(producer(ex, ch, w, 1000, 50));
  producers.spawn(producer(ex, ch, w, 2000, 50));
  producers.spawn(producer(ex, ch, w, 3000, 50));
  co_await producers.join();
  ch.close();
  co_await consumers.join();
}
} // namespace

TEST_CASE("sync: bounded channel pipeline is complete, ordered per producer, deterministic") {
  auto once = [](std::uint64_t seed, std::vector<int>& got) {
    env e(seed);
    exec::run(e.ex, pipeline(e.ex, e.w, got), e.w);
    return e.w.trace_hash();
  };
  std::vector<int> a, b, c;
  auto ha = once(9, a), hb = once(9, b), hc = once(10, c);
  CHECK_EQ(a.size(), 150u);
  CHECK(a == b);
  CHECK_EQ(ha, hb);
  CHECK(ha != hc);
  int last[4] = {0, 0, 0, 0};
  for (int v : a) {
    CHECK(v > last[v / 1000]);
    last[v / 1000] = v;
  }
}

namespace {
using ch2 = sync::channel<int, 2>;
task<void> send_one(ch2& ch, int v, io::cancel_token t, io::result<void>* out) {
  *out = co_await ch.send(v, t);
}
task<void> receive_one(ch2& ch, std::optional<int>* out) { *out = co_await ch.receive(); }

task<void> barging_sender_main(exec::executor& ex, std::vector<int>& got, io::result<void>* ra,
                               io::result<void>* rb, io::result<void>* rc, bool* barged) {
  ch2 ch(ex);
  VTR_ASSERT(ch.try_send(1) && ch.try_send(2)); // full
  exec::task_scope s(ex);
  s.spawn(send_one(ch, 10, {}, ra)); // queued first
  s.spawn(send_one(ch, 20, {}, rb)); // queued second
  co_await ex.sleep_for(milliseconds(1));
  got.push_back(*ch.try_receive()); // frees a slot; the first sender is woken
  // Before the woken sender runs, a third arrives: it must not take the slot.
  *barged = ch.try_send(99);
  s.spawn(send_one(ch, 30, {}, rc)); // and an awaiting third queues behind the others
  while (got.size() < 5)
    got.push_back(*co_await ch.receive());
  co_await s.join();
}

task<void> barging_receiver_main(exec::executor& ex, std::optional<int>* r1, std::optional<int>* r2,
                                 std::optional<int>* barged) {
  ch2 ch(ex);
  exec::task_scope s(ex);
  s.spawn(receive_one(ch, r1));
  s.spawn(receive_one(ch, r2));
  co_await ex.sleep_for(milliseconds(1));
  VTR_ASSERT(ch.try_send(1)); // handed to the first receiver
  *barged = ch.try_receive(); // before it runs: nothing is left to take
  VTR_ASSERT(ch.try_send(2));
  co_await s.join();
}

task<void> close_and_cancel_main(exec::executor& ex, io::result<void>* ra, io::result<void>* rb,
                                 std::size_t* left) {
  ch2 ch(ex);
  VTR_ASSERT(ch.try_send(1) && ch.try_send(2));
  exec::task_scope s(ex);
  io::cancel_source ca;
  s.spawn(send_one(ch, 10, ca.token(), ra));
  s.spawn(send_one(ch, 20, {}, rb));
  co_await ex.sleep_for(milliseconds(1));
  ca.request_cancel();
  co_await ex.sleep_for(milliseconds(1));
  ch.close();
  co_await s.join();
  *left = ch.size();
}
} // namespace

TEST_CASE("sync: a channel sender woken for a slot keeps it against a barging sender") {
  env e;
  std::vector<int> got;
  io::result<void> ra, rb, rc;
  bool barged = true;
  exec::run(e.ex, barging_sender_main(e.ex, got, &ra, &rb, &rc, &barged), e.w);
  CHECK(!barged);
  CHECK(ra.has_value());
  CHECK(rb.has_value());
  CHECK(rc.has_value());
  CHECK(got == std::vector<int>{1, 2, 10, 20, 30});
}

TEST_CASE("sync: a channel receiver woken for a value keeps it against a barging receiver") {
  env e;
  std::optional<int> r1, r2, barged{-1};
  exec::run(e.ex, barging_receiver_main(e.ex, &r1, &r2, &barged), e.w);
  CHECK(!barged.has_value());
  CHECK(r1 == std::optional<int>{1});
  CHECK(r2 == std::optional<int>{2});
}

TEST_CASE("sync: queued channel senders fail with canceled or closed and send nothing") {
  env e;
  io::result<void> ra, rb;
  std::size_t left = 0;
  exec::run(e.ex, close_and_cancel_main(e.ex, &ra, &rb, &left), e.w);
  CHECK(!ra && ra.error() == io::error::canceled);
  CHECK(!rb && rb.error() == io::error::closed);
  CHECK_EQ(left, 2u);
}

namespace {
task<void> worker(exec::executor& ex, sync::mutex& m, int& inside, int& max_inside, int& done) {
  for (int i = 0; i < 5; ++i) {
    auto g = co_await m.lock();
    ++inside;
    if (inside > max_inside)
      max_inside = inside;
    co_await ex.sleep_for(microseconds(10)); // held across a suspension: allowed for async mutex
    --inside;
  }
  ++done;
}
task<void> mutex_main(exec::executor& ex, int& max_inside, int& done) {
  sync::mutex m(ex);
  int inside = 0;
  exec::task_scope s(ex);
  for (int i = 0; i < 4; ++i)
    s.spawn(worker(ex, m, inside, max_inside, done));
  co_await s.join();
}
} // namespace

TEST_CASE("sync: async mutex gives mutual exclusion across suspensions") {
  env e;
  int max_inside = 0, done = 0;
  exec::run(e.ex, mutex_main(e.ex, max_inside, done), e.w);
  CHECK_EQ(max_inside, 1);
  CHECK_EQ(done, 4);
  CHECK(e.w.now() == instant{microseconds(200).ns});
}

namespace {
task<void> waits_event(sync::event& ev, io::cancel_token t, io::result<void>* out) {
  *out = co_await ev.wait(t);
}
task<void> acquire_sem(sync::semaphore& s, io::cancel_token t, io::result<void>* out) {
  *out = co_await s.acquire(t);
}

task<void> cancel_main(exec::executor& ex, io::result<void>* r1, io::result<void>* r2,
                       io::result<void>* r3, std::size_t* sem_left) {
  sync::event ev(ex);
  sync::semaphore sem(ex, 0);
  exec::task_scope s(ex);
  io::cancel_source c1;
  s.spawn(waits_event(ev, c1.token(), r1));
  s.spawn(waits_event(ev, {}, r2));
  s.spawn(acquire_sem(sem, s.token(), r3));
  co_await ex.sleep_for(milliseconds(1));
  c1.request_cancel(); // only the first waiter
  co_await ex.sleep_for(milliseconds(1));
  ev.set();
  s.cancel(); // the semaphore waiter
  co_await s.join();
  sem.release(2);
  *sem_left = sem.available();
}
} // namespace

TEST_CASE("sync: event and semaphore waits are cancelable") {
  env e;
  io::result<void> r1, r2, r3;
  std::size_t left = 0;
  exec::run(e.ex, cancel_main(e.ex, &r1, &r2, &r3, &left), e.w);
  CHECK(!r1 && r1.error() == io::error::canceled);
  CHECK(r2.has_value());
  CHECK(!r3 && r3.error() == io::error::canceled);
  CHECK_EQ(left, 2u); // the canceled waiter consumed nothing
}

namespace {
// Driven by hand so the test can destroy a waiter's frame after it was woken and before
// the executor resumed it.
struct manual {
  struct promise_type {
    manual get_return_object() noexcept {
      return {std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { std::abort(); }
  };
  std::coroutine_handle<promise_type> h;
};

manual takes_permit(sync::semaphore& s, bool* got) {
  if (co_await s.acquire())
    *got = true;
}
manual receives(sync::channel<int, 2>& ch, std::optional<int>* out) {
  *out = co_await ch.receive();
}
manual waits(sync::event& ev, bool* woke) {
  (void)co_await ev.wait();
  *woke = true;
}
} // namespace

TEST_CASE("sync: a waiter destroyed after it was woken leaks nothing") {
  env e;
  // Semaphore: the released unit was handed to a waiter whose frame is destroyed before it
  // runs. It used to be lost (and the executor resumed the freed frame); it passes on.
  sync::semaphore sem(e.ex, 0);
  bool got_a = false, got_b = false;
  auto a = takes_permit(sem, &got_a);
  auto b = takes_permit(sem, &got_b);
  sem.release();
  a.h.destroy(); // granted, posted, never run
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(!got_a);
  CHECK(got_b); // the unit went to the next waiter
  b.h.destroy();
  CHECK_EQ(sem.available(), 0u);
  auto d = takes_permit(sem, &got_a);
  sem.release();
  d.h.destroy(); // granted with no other waiter: back to the count
  CHECK_EQ(sem.available(), 1u);
  CHECK(!got_a);
  CHECK(!e.ex.has_ready());

  // Channel: a value handed to a receiver destroyed before it ran goes to the next one, or
  // back to the front of the channel.
  sync::channel<int, 2> ch(e.ex);
  std::optional<int> r1, r2;
  auto x = receives(ch, &r1);
  auto y = receives(ch, &r2);
  CHECK(ch.try_send(7));
  x.h.destroy();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(r2 == 7);
  y.h.destroy();
  auto z = receives(ch, &r1);
  CHECK(ch.try_send(8));
  z.h.destroy();
  CHECK(!e.ex.has_ready());
  CHECK_EQ(ch.size(), 1u);
  CHECK(ch.try_send(9));
  CHECK(ch.try_receive() == 8); // order kept: it was the oldest
  CHECK(ch.try_receive() == 9);

  // Event: a woken waiter destroyed before it ran is simply forgotten.
  sync::event ev(e.ex);
  bool woke = false;
  auto w = waits(ev, &woke);
  ev.set();
  w.h.destroy();
  CHECK_EQ(e.ex.run_ready(8), 0u);
  CHECK(!woke);
}

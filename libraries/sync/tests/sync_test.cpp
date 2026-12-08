// Several concurrent tasks with timers, channels and cancellation, run deterministically
// under simulation (phase 2 exit criterion).
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/testing/testing.hpp>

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

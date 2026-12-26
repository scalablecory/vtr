// Several concurrent tasks with timers, channels and cancellation, run deterministically
// under simulation (phase 2 exit criterion).
#include <vtr/exec/event_loop.hpp>
#include <vtr/exec/scope.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <coroutine>
#include <cstdlib>
#include <memory>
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
  exec::executor ex{time::clock_ref(clock)};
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
template <class T, std::size_t N>
bool sent(sync::channel<T, N>& ch, std::type_identity_t<T> v) {
  return ch.try_send(v) == sync::send_outcome::sent;
}
using ch2 = sync::channel<int, 2>;
task<void> send_one(ch2& ch, int v, io::cancel_token t, io::result<void>* out) {
  *out = co_await ch.send(v, t);
}
task<void> receive_one(ch2& ch, std::optional<int>* out) { *out = co_await ch.receive(); }

task<void> barging_sender_main(exec::executor& ex, std::vector<int>& got, io::result<void>* ra,
                               io::result<void>* rb, io::result<void>* rc, bool* barged) {
  ch2 ch(ex);
  VTR_ASSERT(sent(ch, 1) && sent(ch, 2)); // full
  exec::task_scope s(ex);
  s.spawn(send_one(ch, 10, {}, ra)); // queued first
  s.spawn(send_one(ch, 20, {}, rb)); // queued second
  co_await ex.sleep_for(milliseconds(1));
  got.push_back(*ch.try_receive()); // frees a slot; the first sender is woken
  // Before the woken sender runs, a third arrives: it must not take the slot.
  *barged = sent(ch, 99);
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
  VTR_ASSERT(sent(ch, 1));    // handed to the first receiver
  *barged = ch.try_receive(); // before it runs: nothing is left to take
  VTR_ASSERT(sent(ch, 2));
  co_await s.join();
}

task<void> close_and_cancel_main(exec::executor& ex, io::result<void>* ra, io::result<void>* rb,
                                 std::size_t* left) {
  ch2 ch(ex);
  VTR_ASSERT(sent(ch, 1) && sent(ch, 2));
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
  // One scenario, two outcomes: the canceled sender and the one failed by close() are
  // queued together, so neither can take the other's place.
  env e;
  io::result<void> ra, rb;
  std::size_t left = 0;
  exec::run(e.ex, close_and_cancel_main(e.ex, &ra, &rb, &left), e.w);
  CHECK(!ra && ra.error() == io::error::canceled);
  CHECK(!rb && rb.error() == io::error::closed);
  CHECK_EQ(left, 2u);
}

namespace {
// A coroutine driven by hand: it runs at once up to its first suspension and is resumed
// only by the executor, so a test sees every wakeup before it runs (run_ready) and can
// destroy a frame after it was woken and before it ran. The frame is destroyed with the
// object unless destroy() was called first.
struct manual {
  struct promise_type {
    manual get_return_object() noexcept {
      return manual{std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { std::abort(); }
  };
  explicit manual(std::coroutine_handle<promise_type> handle) noexcept : h(handle) {}
  manual(manual&& o) noexcept : h(std::exchange(o.h, {})) {}
  manual& operator=(manual&&) = delete;
  ~manual() { destroy(); }
  void destroy() noexcept {
    if (h)
      std::exchange(h, {}).destroy();
  }
  [[nodiscard]] bool done() const noexcept { return h.done(); }
  std::coroutine_handle<promise_type> h;
};

manual waits(sync::event& ev, io::cancel_token t, io::result<void>* out,
             std::vector<int>* log = nullptr, int id = 0) {
  *out = co_await ev.wait(t);
  if (log)
    log->push_back(id);
}
manual acquires(sync::semaphore& s, io::cancel_token t, io::result<void>* out,
                std::vector<int>* log = nullptr, int id = 0) {
  *out = co_await s.acquire(t);
  if (log)
    log->push_back(id);
}
manual locks(sync::mutex& m, sync::mutex::guard* keep, std::vector<int>* log, int id) {
  *keep = co_await m.lock();
  log->push_back(id);
}
template <class T, std::size_t N>
manual sends(sync::channel<T, N>& ch, T v, io::cancel_token t, io::result<void>* out) {
  *out = co_await ch.send(std::move(v), t);
}
template <class T, std::size_t N>
manual receives(sync::channel<T, N>& ch, io::cancel_token t, std::optional<T>* out) {
  *out = co_await ch.receive(t);
}

// Counts live objects, to show what a channel destroys or drops.
struct counted {
  int* live;
  int value;
  counted(int* l, int v) noexcept : live(l), value(v) { ++*live; }
  counted(counted&& o) noexcept : live(o.live), value(o.value) { ++*live; }
  counted& operator=(counted&& o) noexcept {
    value = o.value;
    return *this;
  }
  ~counted() { --*live; }
};

// A result no primitive here produces, so a test can tell "not yet set" apart.
const io::result<void> pending = std::unexpected(io::error::invalid_argument);
} // namespace

// event

TEST_CASE("sync: a set event completes a wait at once; reset makes waits suspend again") {
  env e;
  sync::event ev(e.ex);
  CHECK(!ev.is_set());
  ev.set();
  CHECK(ev.is_set());
  io::result<void> r = pending;
  auto a = waits(ev, {}, &r);
  CHECK(a.done()); // did not suspend
  CHECK(r.has_value());
  ev.reset();
  CHECK(!ev.is_set());
  r = pending;
  auto b = waits(ev, {}, &r);
  CHECK(!b.done());
  ev.set();
  CHECK(!b.done()); // woken through the executor, never inline
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(b.done());
  CHECK(r.has_value());
}

TEST_CASE("sync: set wakes every waiter, oldest first") {
  env e;
  sync::event ev(e.ex);
  std::vector<int> log;
  io::result<void> r[3];
  manual m[] = {waits(ev, {}, &r[0], &log, 1), waits(ev, {}, &r[1], &log, 2),
                waits(ev, {}, &r[2], &log, 3)};
  ev.set();
  CHECK_EQ(e.ex.run_ready(8), 3u);
  CHECK(log == std::vector<int>{1, 2, 3});
  for (auto& x : r)
    CHECK(x.has_value());
}

TEST_CASE("sync: a canceled event wait fails with canceled; other waiters still wake") {
  env e;
  sync::event ev(e.ex);
  io::cancel_source c;
  io::result<void> r1 = pending, r2 = pending;
  auto a = waits(ev, c.token(), &r1);
  auto b = waits(ev, {}, &r2);
  c.request_cancel();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(!r1 && r1.error() == io::error::canceled);
  CHECK(!b.done());
  ev.set();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(r2.has_value());
}

TEST_CASE("sync: an event wait with a token already canceled fails without suspending") {
  env e;
  sync::event ev(e.ex);
  io::cancel_source c;
  c.request_cancel();
  io::result<void> r = pending;
  auto a = waits(ev, c.token(), &r);
  CHECK(a.done());
  CHECK(!r && r.error() == io::error::canceled);
  CHECK(!e.ex.has_ready());
}

TEST_CASE("sync: a canceled event wait says canceled, also when the event is set after") {
  env e;
  sync::event ev(e.ex);
  io::cancel_source c;
  io::result<void> r = pending;
  auto a = waits(ev, c.token(), &r);
  c.request_cancel(); // woken as canceled ...
  ev.set();           // ... and the event is set before it runs
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(!r && r.error() == io::error::canceled);
  CHECK(ev.is_set());
}

TEST_CASE("sync: an event wait that was woken and then canceled succeeds") {
  env e;
  sync::event ev(e.ex);
  io::cancel_source c;
  io::result<void> r = pending;
  auto a = waits(ev, c.token(), &r);
  ev.set();
  c.request_cancel();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(r.has_value());
}

TEST_CASE("sync: an event waiter destroyed after it was woken is forgotten") {
  env e;
  sync::event ev(e.ex);
  io::result<void> r = pending;
  std::vector<int> log;
  auto w = waits(ev, {}, &r, &log, 1);
  ev.set();
  w.destroy(); // posted, never run: the executor must not resume the freed frame
  CHECK_EQ(e.ex.run_ready(8), 0u);
  CHECK(log.empty());
}

TEST_CASE("sync: an event waiter destroyed while queued is removed") {
  env e;
  sync::event ev(e.ex);
  io::result<void> r1 = pending, r2 = pending;
  std::vector<int> log;
  auto a = waits(ev, {}, &r1, &log, 1);
  auto b = waits(ev, {}, &r2, &log, 2);
  a.destroy();
  ev.set();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(log == std::vector<int>{2});
}

// semaphore

TEST_CASE("sync: try_acquire takes units until none are left; release returns them") {
  env e;
  sync::semaphore s(e.ex, 2);
  CHECK_EQ(s.available(), 2u);
  CHECK(s.try_acquire());
  CHECK(s.try_acquire());
  CHECK(!s.try_acquire());
  CHECK_EQ(s.available(), 0u);
  s.release();
  CHECK_EQ(s.available(), 1u);
  s.release(3);
  CHECK_EQ(s.available(), 4u);
  io::result<void> r = pending;
  auto a = acquires(s, {}, &r);
  CHECK(a.done()); // a unit was available: no suspension
  CHECK(r.has_value());
  CHECK_EQ(s.available(), 3u);
}

TEST_CASE("sync: release hands units to waiters oldest first and counts the rest") {
  env e;
  sync::semaphore s(e.ex, 0);
  std::vector<int> log;
  io::result<void> r[3];
  manual m[] = {acquires(s, {}, &r[0], &log, 1), acquires(s, {}, &r[1], &log, 2),
                acquires(s, {}, &r[2], &log, 3)};
  s.release(2);
  CHECK_EQ(s.available(), 0u); // both went to waiters, not to the count
  CHECK(!s.try_acquire());     // and a newcomer cannot take one
  CHECK_EQ(e.ex.run_ready(8), 2u);
  CHECK(log == std::vector<int>{1, 2});
  s.release(2);
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(log == std::vector<int>{1, 2, 3});
  CHECK_EQ(s.available(), 1u);
  for (auto& x : r)
    CHECK(x.has_value());
}

TEST_CASE("sync: a canceled acquire fails with canceled and takes nothing") {
  env e;
  sync::semaphore s(e.ex, 0);
  io::cancel_source c;
  io::result<void> r = pending;
  auto a = acquires(s, c.token(), &r);
  c.request_cancel();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(!r && r.error() == io::error::canceled);
  s.release(2);
  CHECK_EQ(s.available(), 2u); // nothing was handed to the canceled waiter
}

TEST_CASE("sync: an acquire with a token already canceled fails without suspending") {
  env e;
  sync::semaphore s(e.ex, 0);
  io::cancel_source c;
  c.request_cancel();
  io::result<void> r = pending;
  auto a = acquires(s, c.token(), &r);
  CHECK(a.done());
  CHECK(!r && r.error() == io::error::canceled);
  s.release();
  CHECK_EQ(s.available(), 1u);
}

TEST_CASE("sync: a unit given to a waiter destroyed before it ran passes on") {
  // It used to be lost (and the executor resumed the freed frame).
  env e;
  sync::semaphore s(e.ex, 0);
  std::vector<int> log;
  io::result<void> ra = pending, rb = pending;
  auto a = acquires(s, {}, &ra, &log, 1);
  auto b = acquires(s, {}, &rb, &log, 2);
  s.release();
  a.destroy(); // granted, posted, never run
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(log == std::vector<int>{2}); // the unit went to the next waiter
  CHECK_EQ(s.available(), 0u);
  auto d = acquires(s, {}, &ra, &log, 3);
  s.release();
  d.destroy(); // granted with no other waiter: back to the count
  CHECK_EQ(s.available(), 1u);
  CHECK(!e.ex.has_ready());
  CHECK(log == std::vector<int>{2});
}

// mutex

TEST_CASE("sync: a free mutex locks at once; the guard unlocks it") {
  env e;
  sync::mutex m(e.ex);
  CHECK(!m.locked());
  sync::mutex::guard g;
  CHECK(!g.owns_lock());
  std::vector<int> log;
  auto a = locks(m, &g, &log, 1);
  CHECK(a.done());
  CHECK(g.owns_lock());
  CHECK(m.locked());
  g.unlock();
  CHECK(!g.owns_lock());
  CHECK(!m.locked());
  g.unlock(); // a second unlock does nothing
  CHECK(!m.locked());
}

TEST_CASE("sync: lockers wait in arrival order and each unlock passes the mutex on") {
  env e;
  sync::mutex m(e.ex);
  sync::mutex::guard g[3];
  std::vector<int> log;
  auto a = locks(m, &g[0], &log, 1);
  auto b = locks(m, &g[1], &log, 2);
  auto c = locks(m, &g[2], &log, 3);
  CHECK(log == std::vector<int>{1});
  g[0].unlock();
  CHECK(m.locked()); // handed over, never free in between
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(log == std::vector<int>{1, 2});
  g[1].unlock();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(log == std::vector<int>{1, 2, 3});
  g[2].unlock();
  CHECK(!m.locked());
}

TEST_CASE("sync: guards move; assigning over a guard unlocks what it held") {
  env e;
  sync::mutex m1(e.ex), m2(e.ex);
  sync::mutex::guard g1, g2;
  std::vector<int> log;
  auto a = locks(m1, &g1, &log, 1);
  auto b = locks(m2, &g2, &log, 2);
  sync::mutex::guard moved(std::move(g1));
  CHECK(!g1.owns_lock()); // NOLINT(bugprone-use-after-move): moved-from state is specified
  CHECK(moved.owns_lock());
  CHECK(m1.locked());
  moved = std::move(g2); // m1 is unlocked; m2 now held by `moved`
  CHECK(!m1.locked());
  CHECK(m2.locked());
  auto& self = moved;
  moved = std::move(self);
  CHECK(m2.locked());
  {
    sync::mutex::guard last(std::move(moved));
  }
  CHECK(!m2.locked());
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

// channel

TEST_CASE("sync: try_send fills a channel to capacity; try_receive drains it in order") {
  env e;
  sync::channel<int, 3> ch(e.ex);
  CHECK(!ch.try_receive().has_value());
  CHECK(sent(ch, 1));
  CHECK(sent(ch, 2));
  CHECK(sent(ch, 3));
  CHECK(!sent(ch, 4)); // full: dropped
  CHECK_EQ(ch.size(), 3u);
  CHECK(ch.try_receive() == 1);
  CHECK(sent(ch, 5)); // the ring wraps
  CHECK(ch.try_receive() == 2);
  CHECK(ch.try_receive() == 3);
  CHECK(ch.try_receive() == 5);
  CHECK(!ch.try_receive().has_value());
  CHECK_EQ(ch.size(), 0u);
}

TEST_CASE("sync: a send waits only while the channel is full; a receive only while empty") {
  env e;
  sync::channel<int, 1> ch(e.ex);
  io::result<void> s1 = pending, s2 = pending;
  auto a = sends(ch, 1, {}, &s1);
  CHECK(a.done()); // room: no suspension
  CHECK(s1.has_value());
  auto b = sends(ch, 2, {}, &s2);
  CHECK(!b.done()); // full
  std::optional<int> r1, r2;
  auto c = receives(ch, {}, &r1);
  CHECK(c.done()); // a value was there
  CHECK(r1 == 1);
  CHECK(ch.size() == 1u); // the waiting sender's value moved into the freed slot
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(s2.has_value());
  auto d = receives(ch, {}, &r2);
  CHECK(r2 == 2);
  std::optional<int> r3;
  auto f = receives(ch, {}, &r3);
  CHECK(!f.done()); // empty
  CHECK(sent(ch, 3));
  CHECK_EQ(ch.size(), 0u); // handed straight to the receiver
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(r3 == 3);
}

TEST_CASE("sync: after close, receives drain what is left and then get nothing") {
  env e;
  sync::channel<int, 2> ch(e.ex);
  CHECK(sent(ch, 1));
  ch.close();
  CHECK(ch.closed());
  CHECK(!sent(ch, 2));
  io::result<void> s = pending;
  auto a = sends(ch, 3, {}, &s);
  CHECK(a.done());
  CHECK(!s && s.error() == io::error::closed);
  std::optional<int> r1, r2{-1};
  auto b = receives(ch, {}, &r1);
  CHECK(r1 == 1);
  auto c = receives(ch, {}, &r2);
  CHECK(c.done());
  CHECK(!r2.has_value());
}

TEST_CASE("sync: receivers waiting when the channel closes get nothing") {
  env e;
  sync::channel<int, 2> ch(e.ex);
  std::optional<int> r1{-1}, r2{-1};
  auto a = receives(ch, {}, &r1);
  auto b = receives(ch, {}, &r2);
  ch.close();
  CHECK_EQ(e.ex.run_ready(8), 2u);
  CHECK(!r1.has_value());
  CHECK(!r2.has_value());
}

TEST_CASE("sync: a canceled receive gets nothing and takes nothing") {
  env e;
  sync::channel<int, 2> ch(e.ex);
  io::cancel_source c;
  std::optional<int> r{-1};
  auto a = receives(ch, c.token(), &r);
  c.request_cancel();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(!r.has_value());
  CHECK(sent(ch, 4));
  CHECK_EQ(ch.size(), 1u); // not handed to the canceled receiver
}

TEST_CASE("sync: a send with a token already canceled sends only if there is room") {
  env e;
  sync::channel<int, 1> ch(e.ex);
  io::cancel_source c;
  c.request_cancel();
  io::result<void> s1 = pending, s2 = pending;
  auto a = sends(ch, 1, c.token(), &s1);
  CHECK(s1.has_value()); // room: completes without waiting, so the token is not consulted
  auto b = sends(ch, 2, c.token(), &s2);
  CHECK(b.done()); // full: does not queue
  CHECK(!s2 && s2.error() == io::error::canceled);
  CHECK_EQ(ch.size(), 1u);
  CHECK(!e.ex.has_ready());
}

TEST_CASE("sync: a sender destroyed while queued sends nothing") {
  env e;
  sync::channel<int, 1> ch(e.ex);
  CHECK(sent(ch, 1));
  io::result<void> s = pending;
  auto a = sends(ch, 2, {}, &s);
  a.destroy();
  CHECK(ch.try_receive() == 1);
  CHECK_EQ(ch.size(), 0u); // not refilled from the destroyed sender
  CHECK(!e.ex.has_ready());
}

TEST_CASE("sync: a sender destroyed after its value moved in leaves the value sent") {
  env e;
  sync::channel<int, 1> ch(e.ex);
  CHECK(sent(ch, 1));
  io::result<void> s = pending;
  auto a = sends(ch, 2, {}, &s);
  CHECK(ch.try_receive() == 1); // the sender's value moves in and the sender is woken
  a.destroy();                  // before it ran
  CHECK(!e.ex.has_ready());
  CHECK(ch.try_receive() == 2);
}

TEST_CASE("sync: a value given to a receiver destroyed before it ran passes on") {
  env e;
  sync::channel<int, 2> ch(e.ex);
  std::optional<int> r1, r2;
  auto x = receives(ch, {}, &r1);
  auto y = receives(ch, {}, &r2);
  CHECK(sent(ch, 7));
  x.destroy();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(r2 == 7); // to the next receiver
  auto z = receives(ch, {}, &r1);
  CHECK(sent(ch, 8));
  z.destroy();
  CHECK(!e.ex.has_ready());
  CHECK_EQ(ch.size(), 1u); // back into the channel
  CHECK(sent(ch, 9));
  CHECK(ch.try_receive() == 8); // at the front: it was the oldest
  CHECK(ch.try_receive() == 9);
}

TEST_CASE("sync: a value given back to a channel that filled since is destroyed") {
  env e;
  int live = 0;
  {
    sync::channel<counted, 2> ch(e.ex);
    std::optional<counted> r;
    auto z = receives(ch, {}, &r);
    CHECK(sent(ch, counted(&live, 1))); // handed to z
    CHECK(sent(ch, counted(&live, 2)));
    CHECK(sent(ch, counted(&live, 3))); // full
    CHECK_EQ(live, 3);
    CHECK_EQ(ch.lost(), 0u);
    z.destroy(); // no room to give 1 back
    CHECK_EQ(live, 2);
    CHECK_EQ(ch.lost(), 1u);
    CHECK(ch.try_receive()->value == 2);
    auto y = receives(ch, {}, &r); // 3
    auto x = receives(ch, {}, &r);
    CHECK(sent(ch, counted(&live, 4))); // handed to x
    x.destroy();                        // room: 4 goes back
    CHECK_EQ(ch.size(), 1u);
    CHECK_EQ(ch.lost(), 1u);
  }
  CHECK_EQ(live, 0);
}

TEST_CASE("sync: destroying a channel destroys the values left in it") {
  env e;
  int live = 0;
  {
    sync::channel<counted, 3> ch(e.ex);
    CHECK(sent(ch, counted(&live, 1)));
    CHECK(sent(ch, counted(&live, 2)));
    CHECK_EQ(live, 2);
  }
  CHECK_EQ(live, 0);
}

TEST_CASE("sync: channels carry move-only values") {
  env e;
  sync::channel<std::unique_ptr<int>, 1> ch(e.ex);
  CHECK(sent(ch, std::make_unique<int>(5)));
  io::result<void> s = pending;
  auto a = sends(ch, std::make_unique<int>(6), {}, &s);
  auto v = ch.try_receive();
  REQUIRE(v.has_value());
  CHECK_EQ(**v, 5);
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(s.has_value());
  auto w = ch.try_receive();
  REQUIRE(w.has_value());
  CHECK_EQ(**w, 6);
}

namespace {
using letters = sync::channel<std::unique_ptr<int>, 1>;
manual sends_own(letters& ch, std::unique_ptr<int>& letter, io::cancel_token t,
                 io::result<void>* out) {
  *out = co_await ch.send(letter, t);
}
} // namespace
TEST_CASE("sync: a value that could not be sent is still the caller's") {
  env e;
  letters ch(e.ex);
  auto first = std::make_unique<int>(1), second = std::make_unique<int>(2);
  io::result<void> r = pending;
  auto sent_at_once = sends_own(ch, first, {}, &r);
  CHECK(r.has_value());
  CHECK(!first); // sent, so it is gone

  io::cancel_source off;
  io::result<void> canceled = pending, closed = pending, late = pending;
  auto a = sends_own(ch, second, off.token(), &canceled);
  CHECK(second); // it waits for room, and stays where it is
  off.request_cancel();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK((!canceled && canceled.error() == io::error::canceled));
  REQUIRE(second);
  auto b = sends_own(ch, second, {}, &closed);
  ch.close();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK((!closed && closed.error() == io::error::closed));
  auto c = sends_own(ch, second, {}, &late);
  CHECK((!late && late.error() == io::error::closed));
  REQUIRE(second);
  CHECK_EQ(*second, 2);
}

TEST_CASE("sync: a value that waited for room is moved from its place once there is some") {
  env e;
  letters ch(e.ex);
  auto first = std::make_unique<int>(1), second = std::make_unique<int>(2);
  io::result<void> r = pending, later = pending;
  auto a = sends_own(ch, first, {}, &r);
  auto b = sends_own(ch, second, {}, &later);
  REQUIRE(second);
  CHECK(ch.try_receive().has_value());
  CHECK(!second);
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(later.has_value());
  const auto got = ch.try_receive();
  REQUIRE(got.has_value());
  CHECK_EQ(**got, 2);
}

// What was granted and then canceled is not lost: the wait succeeds.

TEST_CASE("sync: a semaphore unit granted and then canceled is the waiter's") {
  env e;
  sync::semaphore s(e.ex, 0);
  io::cancel_source c;
  io::result<void> r = pending;
  auto a = acquires(s, c.token(), &r);
  s.release();
  c.request_cancel();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(r.has_value());
  CHECK_EQ(s.available(), 0u);
}

TEST_CASE("sync: a semaphore of one unit canceled before the release keeps the unit") {
  env e;
  sync::semaphore s(e.ex, 0);
  io::cancel_source c;
  io::result<void> r = pending;
  auto a = acquires(s, c.token(), &r);
  c.request_cancel();
  s.release(); // before the canceled waiter runs
  CHECK_EQ(s.available(), 1u);
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(!r && r.error() == io::error::canceled);
  CHECK_EQ(s.available(), 1u);
}

TEST_CASE("sync: a value handed to a receiver that is then canceled is received") {
  env e;
  sync::channel<int, 1> ch(e.ex);
  io::cancel_source c;
  std::optional<int> r;
  auto a = receives(ch, c.token(), &r);
  CHECK(sent(ch, 5));
  c.request_cancel();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(r == 5);
}

TEST_CASE("sync: a send whose value moved in succeeds when it is then canceled") {
  env e;
  sync::channel<int, 1> ch(e.ex);
  io::cancel_source c;
  io::result<void> s = pending;
  CHECK(sent(ch, 1));
  auto a = sends(ch, 2, c.token(), &s);
  CHECK(ch.try_receive() == 1);
  c.request_cancel();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(s.has_value());
  CHECK(ch.try_receive() == 2);
}

// The primitive is destroyed after it woke a task and before that task runs. It lies on the
// heap, where AddressSanitizer sees a task that reads it.

TEST_CASE("sync: an event may be set and destroyed before the tasks it woke run") {
  env e;
  auto ev = std::make_unique<sync::event>(e.ex);
  io::result<void> r1 = pending, r2 = pending;
  auto a = waits(*ev, {}, &r1);
  auto b = waits(*ev, {}, &r2);
  ev->set();
  ev.reset();
  b.destroy(); // one of them never runs
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(r1.has_value());
}

TEST_CASE("sync: an event may be destroyed after its waits were canceled") {
  env e;
  auto ev = std::make_unique<sync::event>(e.ex);
  io::cancel_source c;
  io::result<void> r1 = pending, r2 = pending;
  auto a = waits(*ev, c.token(), &r1);
  auto b = waits(*ev, c.token(), &r2);
  c.request_cancel();
  ev.reset();
  b.destroy();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(!r1 && r1.error() == io::error::canceled);
}

TEST_CASE("sync: a semaphore destroyed after a release leaves the units with their waiters") {
  env e;
  auto s = std::make_unique<sync::semaphore>(e.ex, 0);
  io::cancel_source c;
  io::result<void> r1 = pending, r2 = pending, r3 = pending, r4 = pending;
  auto a = acquires(*s, {}, &r1);
  auto b = acquires(*s, {}, &r2);
  auto canceled = acquires(*s, c.token(), &r3);
  auto canceled_too = acquires(*s, c.token(), &r4);
  s->release(2);
  c.request_cancel();
  s.reset();
  b.destroy(); // its unit goes with the semaphore
  canceled_too.destroy();
  CHECK_EQ(e.ex.run_ready(8), 2u);
  CHECK(r1.has_value());
  CHECK(!r3 && r3.error() == io::error::canceled);
}

TEST_CASE("sync: a mutex destroyed after it was handed on gives a guard that holds nothing") {
  env e;
  auto m = std::make_unique<sync::mutex>(e.ex);
  sync::mutex::guard g[3];
  std::vector<int> log;
  auto a = locks(*m, &g[0], &log, 1);
  auto b = locks(*m, &g[1], &log, 2);
  g[0].unlock();
  m.reset();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(log == std::vector<int>{1, 2});
  CHECK(!g[1].owns_lock());

  m = std::make_unique<sync::mutex>(e.ex);
  auto c = locks(*m, &g[0], &log, 3);
  auto d = locks(*m, &g[2], &log, 4);
  g[0].unlock();
  m.reset();
  d.destroy(); // before it ran
  CHECK(!e.ex.has_ready());
}

TEST_CASE("sync: a mutex destroyed while a guard holds it panics") {
  const auto [panicked, text] = testing::panics_with([] {
    env e;
    sync::mutex::guard g;
    std::vector<int> log;
    auto m = std::make_unique<sync::mutex>(e.ex);
    auto a = locks(*m, &g, &log, 1);
    m.reset();
    testing::exit_child(0); // not on to g, which would read the mutex
  });
  CHECK(panicked);
  CHECK(text.contains("a sync::mutex was destroyed while it was locked"));
}

TEST_CASE("sync: a channel destroyed after it handed a value over leaves it with the receiver") {
  env e;
  int live = 0;
  auto ch = std::make_unique<sync::channel<counted, 2>>(e.ex);
  io::cancel_source c;
  std::optional<counted> r1, r2, r3, r4;
  auto a = receives(*ch, {}, &r1);
  auto b = receives(*ch, {}, &r2);
  auto canceled = receives(*ch, c.token(), &r3);
  auto canceled_too = receives(*ch, c.token(), &r4);
  CHECK(sent(*ch, counted(&live, 1)));
  CHECK(sent(*ch, counted(&live, 2)));
  c.request_cancel();
  ch.reset();
  CHECK_EQ(live, 2);
  b.destroy(); // its value goes with it
  canceled_too.destroy();
  CHECK_EQ(live, 1);
  CHECK_EQ(e.ex.run_ready(8), 2u);
  REQUIRE(r1.has_value());
  CHECK_EQ(r1->value, 1);
  CHECK(!r3.has_value());
}

TEST_CASE("sync: a channel may be closed and destroyed before the tasks it woke run") {
  env e;
  auto ch = std::make_unique<sync::channel<int, 1>>(e.ex);
  io::result<void> s1 = pending, s2 = pending, s3 = pending;
  CHECK(sent(*ch, 1));
  auto a = sends(*ch, 2, {}, &s1);
  auto b = sends(*ch, 3, {}, &s2);
  auto d = sends(*ch, 4, {}, &s3);
  CHECK(ch->try_receive() == 1); // 2 moves in
  ch->close();
  ch.reset();
  d.destroy();
  CHECK_EQ(e.ex.run_ready(8), 2u);
  CHECK(s1.has_value());
  CHECK(!s2 && s2.error() == io::error::closed);

  ch = std::make_unique<sync::channel<int, 1>>(e.ex);
  std::optional<int> r1{-1}, r2{-1};
  auto x = receives(*ch, {}, &r1);
  auto y = receives(*ch, {}, &r2);
  ch->close();
  ch.reset();
  y.destroy();
  CHECK_EQ(e.ex.run_ready(8), 1u);
  CHECK(!r1.has_value());
}

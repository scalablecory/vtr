// The doorbell: rings at every moment around a wait, from this thread and others, and its end
// with a packet at each stage on the port (decision 0214).
#include "fixtures.hpp"

#include <optional>
#include <thread>
#include <vector>
#include <vtr/iocp/doorbell.hpp>

using namespace vtr;
using namespace vtr::iocp::testing;
using iocp::doorbell;
using iocp::port;

namespace {
time::instant now() { return iocp::monotonic_clock{}.now(); }

struct outcome {
  int ends = 0;
  bool rang = false;
  std::uint64_t rings = 0;
};
task<void> wait_once(doorbell& bell, outcome* out, io::cancel_token stop = {}) {
  out->rang = co_await bell.wait(stop);
  out->rings = out->rang ? bell.rings() : 0;
  ++out->ends;
}

// Turns the loop often enough for anything already under way to arrive.
void settle(port& p) {
  for (int i = 0; i < 3; ++i)
    p.wait(now() + time::milliseconds(5));
}
} // namespace

TEST_CASE("iocp doorbell: rings before the wait end it once, with their count") {
  port p;
  doorbell bell = doorbell::open(p);
  for (int i = 0; i < 3; ++i)
    bell.ring();
  outcome first;
  CHECK(drive(p, wait_once(bell, &first)));
  CHECK(first.rang);
  CHECK_EQ(first.rings, 3u);
  // The three were one wake: the next wait has nothing to end it.
  outcome second;
  start_detached(wait_once(bell, &second));
  settle(p);
  CHECK_EQ(second.ends, 0);
  bell.ring();
  CHECK(turn_until(p, [&] { return second.ends == 1; }));
  CHECK_EQ(second.rings, 1u);
}

TEST_CASE("iocp doorbell: a wait never ends inside its own call or a ring's") {
  port p;
  doorbell bell = doorbell::open(p);
  bell.ring();
  outcome out;
  start_detached(wait_once(bell, &out));
  CHECK_EQ(out.ends, 0);
  bell.ring();
  CHECK_EQ(out.ends, 0);
  CHECK(turn_until(p, [&] { return out.ends == 1; }));
  CHECK_EQ(out.rings, 2u);
}

TEST_CASE("iocp doorbell: another thread's ring wakes a port asleep without a deadline") {
  port p;
  doorbell bell = doorbell::open(p);
  outcome out;
  start_detached(wait_once(bell, &out));
  std::thread other([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    bell.ring();
  });
  while (out.ends == 0)
    p.wait(time::instant::max());
  other.join();
  CHECK_EQ(out.rings, 1u);
}

TEST_CASE("iocp doorbell: two threads that wake each other lose no ring") {
  constexpr std::uint64_t rounds = 20'000;
  port ports[2];
  doorbell bells[2] = {doorbell::open(ports[0]), doorbell::open(ports[1])};
  std::uint64_t seen[2] = {};
  const auto side = [&](int me) {
    struct loop {
      static task<void> run(doorbell& mine, doorbell& other, bool starts, std::uint64_t* seen) {
        if (starts)
          other.ring();
        while (*seen < rounds) {
          co_await mine.wait();
          *seen += mine.rings();
          if (*seen < rounds || !starts)
            other.ring();
        }
      }
    };
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(loop::run(bells[me], bells[1 - me], me == 0, &seen[me]), &hook);
    while (!hook.done)
      ports[me].wait(time::instant::max()); // a lost ring hangs here: ctest ends it
  };
  std::thread other(side, 1);
  side(0);
  other.join();
  CHECK_EQ(seen[0], rounds);
  CHECK_EQ(seen[1], rounds);
}

TEST_CASE("iocp doorbell: every ring of four threads is counted") {
  constexpr std::uint64_t each = 50'000;
  port p;
  doorbell bell = doorbell::open(p);
  std::thread ringers[4];
  for (auto& t : ringers)
    t = std::thread([&] {
      for (std::uint64_t i = 0; i < each; ++i)
        bell.ring();
    });
  std::uint64_t seen = 0;
  bool in_time = true;
  while (in_time && seen < 4 * each) {
    outcome out;
    in_time = drive(p, wait_once(bell, &out));
    seen += out.rings;
  }
  for (auto& t : ringers)
    t.join();
  CHECK_EQ(seen, 4 * each);
}

TEST_CASE("iocp doorbell: a canceled wait ends from the loop and leaves later rings") {
  port p;
  doorbell bell = doorbell::open(p);
  io::cancel_source stop;
  outcome canceled;
  start_detached(wait_once(bell, &canceled, stop.token()));
  stop.request_cancel();
  CHECK_EQ(canceled.ends, 0);
  CHECK(turn_until(p, [&] { return canceled.ends == 1; }));
  CHECK(!canceled.rang);
  outcome already;
  CHECK(drive(p, wait_once(bell, &already, stop.token()))); // canceled before it began
  CHECK(!already.rang);
  // The tie of the canceled wait takes this ring's packet with nobody waiting.
  bell.ring();
  settle(p);
  outcome next;
  CHECK(drive(p, wait_once(bell, &next)));
  CHECK(next.rang);
  CHECK_EQ(next.rings, 1u);
}

TEST_CASE("iocp doorbell: a ring counted before its packet came does not end the next wait") {
  port p;
  doorbell bell = doorbell::open(p);
  io::cancel_source stop;
  outcome out;
  start_detached(wait_once(bell, &out, stop.token())); // leaves the event tied
  stop.request_cancel();
  CHECK(turn_until(p, [&] { return out.ends == 1; }));
  bell.ring();
  struct twice {
    static task<void> run(doorbell& on, std::uint64_t* first, std::uint64_t* second) {
      co_await on.wait(); // finds the count; the packet is still to come
      *first = on.rings();
      co_await on.wait(); // begins before that packet comes
      *second = on.rings();
    }
  };
  std::uint64_t first = 0, second = 0;
  start_detached(twice::run(bell, &first, &second));
  settle(p);
  CHECK_EQ(first, 1u);
  CHECK_EQ(second, 0u);
  bell.ring();
  CHECK(turn_until(p, [&] { return second != 0; }));
  CHECK_EQ(second, 1u);
}

namespace {
// A coroutine that runs at once and whose frame goes with this object, suspended or not.
struct abandonable {
  struct promise_type {
    abandonable get_return_object() noexcept {
      return abandonable(std::coroutine_handle<promise_type>::from_promise(*this));
    }
    std::suspend_never initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    void return_void() noexcept {}
    void unhandled_exception() noexcept { panic("unexpected"); }
  };
  explicit abandonable(std::coroutine_handle<promise_type> h) noexcept : frame(h) {}
  abandonable(const abandonable&) = delete;
  abandonable& operator=(const abandonable&) = delete;
  ~abandonable() { frame.destroy(); }
  std::coroutine_handle<promise_type> frame;
};
abandonable wait_abandonably(doorbell& bell, outcome* out, io::cancel_token stop) {
  co_await bell.wait(stop);
  ++out->ends;
}
} // namespace

TEST_CASE("iocp doorbell: an abandoned wait keeps its rings for the next one") {
  port p;
  doorbell bell = doorbell::open(p);
  for (const bool canceled : {false, true}) {
    io::cancel_source stop;
    outcome out;
    {
      const abandonable waiting = wait_abandonably(bell, &out, stop.token());
      if (canceled)
        stop.request_cancel();
      bell.ring();
    }
    settle(p);
    CHECK_EQ(out.ends, 0);
    outcome next;
    CHECK(drive(p, wait_once(bell, &next)));
    CHECK_EQ(next.rings, 1u);
  }
}

TEST_CASE("iocp doorbell: a doorbell moved keeps its rings and its tie") {
  port p;
  doorbell bell = doorbell::open(p);
  bell.ring();
  doorbell moved = std::move(bell);
  CHECK(!bell.valid()); // NOLINT(bugprone-use-after-move): the emptied state is the claim
  outcome out;
  CHECK(drive(p, wait_once(moved, &out)));
  CHECK_EQ(out.rings, 1u);
  moved = doorbell::open(p);
  outcome fresh;
  start_detached(wait_once(moved, &fresh));
  settle(p);
  CHECK_EQ(fresh.ends, 0);
  moved.ring();
  CHECK(turn_until(p, [&] { return fresh.ends == 1; }));
}

namespace {
// A doorbell left tied by a canceled wait.
void leave_tied(port& p, doorbell& bell) {
  io::cancel_source stop;
  outcome out;
  start_detached(wait_once(bell, &out, stop.token()));
  stop.request_cancel();
  CHECK(turn_until(p, [&] { return out.ends == 1; }));
}
// The process's handles, once what Windows opens for a first port is open.
unsigned handles_at_rest() {
  {
    const port first;
  }
  return open_handles();
}
} // namespace

TEST_CASE("iocp doorbell: destroyed tied, or with its packet queued, it leaves nothing") {
  const unsigned before = handles_at_rest();
  {
    port p;
    const unsigned with_port = open_handles();
    for (const bool rung : {false, true}) {
      doorbell bell = doorbell::open(p);
      leave_tied(p, bell);
      if (rung)
        bell.ring();
    }
    {
      // Its pass is due too: the wait was canceled and then abandoned.
      doorbell bell = doorbell::open(p);
      io::cancel_source stop;
      outcome out;
      {
        const abandonable waiting = wait_abandonably(bell, &out, stop.token());
        stop.request_cancel();
      }
    }
    // Its memory, most likely, with a pointer that a port still holding it would follow.
    std::vector<std::vector<std::uint64_t>> reused;
    for (std::size_t words = 8; words <= 24; ++words)
      for (int i = 0; i < 20; ++i)
        reused.emplace_back(words, 0xeeee'eeee'eeee'eeee);
    CHECK_EQ(open_handles(), with_port);
    // Nothing is to come, so a poll does not ask Windows.
    const auto dequeues = p.stats().dequeues;
    p.poll();
    CHECK_EQ(p.stats().dequeues, dequeues);
  } // the port waits for every packet due: one lost count hangs here
  CHECK_EQ(open_handles(), before);
}

TEST_CASE("iocp doorbell: a ringer keeps the rings from before its port and from after") {
  iocp::ringer by;
  by.ring();
  by.ring();
  {
    port p;
    doorbell bell = doorbell::open(p, by);
    outcome out;
    CHECK(drive(p, wait_once(bell, &out)));
    CHECK_EQ(out.rings, 2u);
    // The doorbell goes while it is tied, with a ring that it has not seen.
    leave_tied(p, bell);
    by.ring();
  }
  by.ring(); // no port, no doorbell
  port p;
  doorbell bell = doorbell::open(p, by);
  outcome out;
  CHECK(drive(p, wait_once(bell, &out)));
  CHECK_EQ(out.rings, 2u);
}

TEST_CASE("iocp doorbell: a doorbell destroyed while the port holds its packet") {
  const unsigned before = handles_at_rest();
  {
    port p;
    doorbell first = doorbell::open(p);
    std::optional<doorbell> second = doorbell::open(p);
    leave_tied(p, *second);
    struct destroyer {
      static task<void> run(doorbell& on, std::optional<doorbell>* victim, bool* done) {
        co_await on.wait();
        victim->reset();
        *done = true;
      }
    };
    bool done = false;
    start_detached(destroyer::run(first, &second, &done));
    // Both packets are queued, the destroyer's first, and one dequeue takes both.
    first.ring();
    second->ring();
    const auto dequeues = p.stats().dequeues;
    p.poll();
    CHECK(done);
    CHECK_EQ(p.stats().dequeues, dequeues + 1);
  }
  CHECK_EQ(open_handles(), before);
}

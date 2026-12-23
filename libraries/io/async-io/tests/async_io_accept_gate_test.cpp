// io::accept_gate: an accept loop's failure path. A stop ends the loop uncounted, a peer's
// abort is retried at once, no descriptor free waits for one of the server's connections
// to end (no timer: the sleep is until instant::max and the connection's end wakes it),
// and memory or descriptors with no connection open pause for the back-off.
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/accept_gate.hpp>
#include <vtr/testing/testing.hpp>

#include <coroutine>
#include <utility>

using namespace vtr::io;

namespace {

// A timer service whose sleep is completed by hand, as async_io_test.cpp's manual_timers;
// a requested token completes it canceled at once, as the executor's sleep does.
struct hand_timers {
  vtr::time::instant asked_at{};
  cancel_token asked_token{};
  std::coroutine_handle<> waiter{};
  unsigned waits = 0; // sleeps suspended on
  vtr::time::instant now() const noexcept { return vtr::time::instant{1000}; }
  struct sleep_awaiter {
    hand_timers* owner;
    vtr::time::instant at;
    cancel_token tok;
    bool await_ready() noexcept { return tok.requested(); }
    void await_suspend(std::coroutine_handle<> h) noexcept {
      ++owner->waits;
      owner->asked_at = at;
      owner->asked_token = tok;
      owner->waiter = h;
    }
    result<void> await_resume() noexcept { return {}; }
  };
  sleep_awaiter sleep_until(vtr::time::instant at, cancel_token tok) noexcept {
    return {this, at, tok};
  }
  struct deadline {
    deadline(hand_timers&, cancel_source&, vtr::time::instant) noexcept {}
  };
  void wake() { std::exchange(waiter, {}).resume(); }
};
static_assert(timer_service<hand_timers>);

struct outcome_seen {
  bool done = false;
  bool go_on = false;
};

vtr::task<void> after_one(accept_gate& gate, error code, hand_timers& t, std::uint64_t active,
                          std::uint64_t& errors, cancel_token stop, outcome_seen* out) {
  out->go_on = co_await gate.after(code, t, vtr::time::milliseconds(100), active, errors, stop);
  out->done = true;
}

} // namespace

TEST_CASE("async-io accept gate: failed accepts are classified: stop, retry at once, wait for "
          "a close, or back off") {
  CHECK(after_failed_accept(error::canceled, 1) == accept_action::stop);
  CHECK(after_failed_accept(error::closed, 1) == accept_action::stop);
  CHECK(after_failed_accept(error::connection_aborted, 1) == accept_action::retry_now);
  CHECK(after_failed_accept(error::connection_reset, 1) == accept_action::retry_now);
  CHECK(after_failed_accept(error::no_buffer_space, 1) == accept_action::back_off);
  CHECK(after_failed_accept(error::io_failure, 1) == accept_action::back_off);
  CHECK(after_failed_accept(error::no_descriptors, 1) == accept_action::wait_for_close);
  CHECK(after_failed_accept(error::no_descriptors, 0) == accept_action::back_off);
  CHECK(is_accept_outcome(error::no_descriptors)); // a value of accept, not a throw
}

TEST_CASE("async-io accept gate: a stopped or closed accept ends the loop, uncounted") {
  accept_gate gate;
  hand_timers t;
  std::uint64_t errors = 0;
  for (const error code : {error::canceled, error::closed}) {
    outcome_seen seen;
    vtr::start_detached(after_one(gate, code, t, 1, errors, {}, &seen));
    CHECK(seen.done);
    CHECK(!seen.go_on);
  }
  CHECK_EQ(errors, 0u);
  CHECK_EQ(t.waits, 0u);
}

TEST_CASE("async-io accept gate: a connection its peer gave up is counted and the next accept "
          "is at once") {
  accept_gate gate;
  hand_timers t;
  std::uint64_t errors = 0;
  outcome_seen seen;
  vtr::start_detached(after_one(gate, error::connection_aborted, t, 0, errors, {}, &seen));
  CHECK(seen.done);
  CHECK(seen.go_on);
  CHECK_EQ(errors, 1u);
  CHECK_EQ(t.waits, 0u);
}

TEST_CASE("async-io accept gate: no descriptor free waits for a connection's end, with no "
          "timer") {
  accept_gate gate;
  hand_timers t;
  std::uint64_t errors = 0;
  outcome_seen seen;
  vtr::start_detached(after_one(gate, error::no_descriptors, t, 3, errors, {}, &seen));
  CHECK(!seen.done);
  CHECK_EQ(t.waits, 1u);
  CHECK(t.asked_at == vtr::time::instant::max()); // never by time
  CHECK_EQ(errors, 1u);
  CHECK(!t.asked_token.requested());
  gate.connection_ended();
  CHECK(t.asked_token.requested()); // the wake, which a real service posts
  t.wake();
  CHECK(seen.done);
  CHECK(seen.go_on);
  gate.connection_ended(); // with no loop waiting: nothing to wake
}

namespace {
vtr::task<void> after_woken_by(accept_gate& gate, hand_timers& t, std::uint64_t& errors,
                               cancel_token wake, outcome_seen* out) {
  out->go_on = co_await gate.after(error::no_descriptors, t, vtr::time::milliseconds(100), 3,
                                   errors, {}, wake);
  out->done = true;
}
} // namespace

TEST_CASE("async-io accept gate: a wait for a close given a wake token waits for it, not for "
          "a connection's end") {
  // A listener whose descriptors close after their connections end (io_uring's deferred
  // close) gives the token fired when one is actually free (accept_loop.hpp).
  accept_gate gate;
  hand_timers t;
  std::uint64_t errors = 0;
  cancel_source freed;
  outcome_seen seen;
  vtr::start_detached(after_woken_by(gate, t, errors, freed.token(), &seen));
  CHECK(!seen.done);
  CHECK(t.asked_at == vtr::time::instant::max());
  gate.connection_ended(); // the connection ended; its descriptor is not free yet
  CHECK(!t.asked_token.requested());
  freed.request_cancel(); // now it is
  CHECK(t.asked_token.requested());
  t.wake();
  CHECK(seen.done);
  CHECK(seen.go_on);
  CHECK_EQ(errors, 1u);
}

TEST_CASE("async-io accept gate: a connection's end wakes every loop of the server waiting, "
          "and the next failure waits again") {
  accept_gate gate; // a plain and a TLS listener's loops share their server's gate
  hand_timers plain, secure;
  std::uint64_t errors = 0;
  outcome_seen a, b;
  vtr::start_detached(after_one(gate, error::no_descriptors, plain, 2, errors, {}, &a));
  vtr::start_detached(after_one(gate, error::no_descriptors, secure, 2, errors, {}, &b));
  REQUIRE(!a.done);
  REQUIRE(!b.done);
  gate.connection_ended();
  CHECK(plain.asked_token.requested());
  CHECK(secure.asked_token.requested());
  plain.wake();
  secure.wake();
  CHECK(a.done);
  CHECK(b.done);
  CHECK_EQ(errors, 2u);
  outcome_seen again; // the gate is ready for the next wait: not left woken
  vtr::start_detached(after_one(gate, error::no_descriptors, plain, 1, errors, {}, &again));
  CHECK(!again.done);
  CHECK(!plain.asked_token.requested());
  gate.connection_ended();
  CHECK(plain.asked_token.requested()); // woken again
  plain.wake();
  CHECK(again.done);
}

TEST_CASE("async-io accept gate: no descriptor free with no connection open, and no memory, "
          "pause for the back-off") {
  for (const error code : {error::no_descriptors, error::no_buffer_space, error::io_failure}) {
    accept_gate gate;
    hand_timers t;
    std::uint64_t errors = 0;
    outcome_seen seen;
    vtr::start_detached(after_one(gate, code, t, 0, errors, {}, &seen));
    CHECK(!seen.done);
    CHECK(t.asked_at == vtr::time::instant{1000} + vtr::time::milliseconds(100));
    gate.connection_ended(); // not what this waits for
    CHECK(!t.asked_token.requested());
    t.wake();
    CHECK(seen.done);
    CHECK(seen.go_on);
    CHECK_EQ(errors, 1u);
  }
}

TEST_CASE("async-io accept gate: a stop during a wait ends it, and the loop") {
  accept_gate gate;
  hand_timers t;
  cancel_source stop;
  std::uint64_t errors = 0;
  outcome_seen seen;
  vtr::start_detached(after_one(gate, error::no_descriptors, t, 1, errors, stop.token(), &seen));
  REQUIRE(!seen.done);
  stop.request_cancel();
  CHECK(t.asked_token.requested());
  t.wake();
  CHECK(seen.done);
  CHECK(!seen.go_on);
}

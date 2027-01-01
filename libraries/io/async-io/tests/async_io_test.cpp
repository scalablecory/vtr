#include <vtr/coro/detached.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <array>
#include <coroutine>
#include <deque>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace vtr::io;

TEST_CASE("async-io: cancel callbacks run once in order, unregister works") {
  cancel_source src;
  auto tok = src.token();
  static int order[3];
  static int n;
  n = 0;
  cancel_registration a, b, c;
  CHECK(tok.register_callback(a, [](cancel_registration*) noexcept { order[n++] = 1; }));
  CHECK(tok.register_callback(b, [](cancel_registration*) noexcept { order[n++] = 2; }));
  CHECK(tok.register_callback(c, [](cancel_registration*) noexcept { order[n++] = 3; }));
  b.unregister();
  src.request_cancel();
  src.request_cancel();
  CHECK_EQ(n, 2);
  CHECK_EQ(order[0], 1);
  CHECK_EQ(order[1], 3);
  CHECK(tok.requested());
  cancel_registration d;
  CHECK(!tok.register_callback(d, [](cancel_registration*) noexcept {}));
  CHECK(!cancel_token{}.register_callback(d, [](cancel_registration*) noexcept {}));
}

TEST_CASE("async-io: op table generations reject stale completions") {
  op_table<int, 2> t;
  auto* s = t.allocate();
  REQUIRE(s);
  auto id = t.id_of(*s);
  t.complete(id, 5);
  CHECK(s->state == slot_state::completed);
  CHECK(!t.complete(id, 6)); // duplicate
  t.release(*s);
  auto* s2 = t.allocate();
  CHECK(s2 == s); // reused
  CHECK(t.lookup(id) == nullptr);
  CHECK(!t.complete(id, 7)); // stale id for the reused slot
  CHECK_EQ(t.stats().stale_completions, 2u);
  auto* s3 = t.allocate();
  CHECK(s3 != nullptr);
  CHECK(t.allocate() == nullptr);
  CHECK_EQ(t.stats().exhausted, 1u);
  t.release(*s2);
  t.release(*s3);
}

namespace {
struct queued_op {
  int tag = 0;
  bool cancel = false;
};
} // namespace

TEST_CASE("async-io: an op queue keeps submission order and takes a canceled op from the middle") {
  op_queue<queued_op, 3> queue;
  std::array<op_table<queued_op, 3>::slot*, 3> ops{};
  for (int i = 0; i < 3; ++i) {
    ops[i] = queue.table().allocate();
    REQUIRE(ops[i]);
    ops[i]->payload.tag = i;
    queue.push(*ops[i]);
  }
  CHECK_EQ(queue.size(), 3u);
  CHECK(!queue.any_canceled());
  CHECK(!queue.complete_canceled(-1));
  ops[1]->payload.cancel = true;
  CHECK(queue.any_canceled());
  CHECK(queue.complete_canceled(-1)); // the middle one, out of the queue
  CHECK(ops[1]->state == slot_state::completed);
  CHECK_EQ(ops[1]->result, -1);
  CHECK(!queue.any_canceled());
  CHECK_EQ(queue.size(), 2u);
  op_id id{};
  CHECK_EQ(queue.front(id)->payload.tag, 0);
  queue.pop();
  CHECK_EQ(queue.front(id)->payload.tag, 2); // the order around the canceled one is kept
  queue.table().release(*ops[1]);
  auto* again = queue.table().allocate(); // the ring wraps past its end
  REQUIRE(again);
  again->payload.tag = 3;
  queue.push(*again);
  queue.complete(id, 5);
  queue.pop();
  CHECK_EQ(queue.front(id)->payload.tag, 3);
  queue.pop();
  CHECK(queue.empty());
  CHECK(queue.front(id) == nullptr);
  queue.pop(); // popping an empty queue changes nothing
  CHECK_EQ(queue.size(), 0u);
}

TEST_CASE("async-io: abandoned slot keeps its buffer until terminal completion") {
  vtr::fixed_buffer_pool<64, 1> pool;
  op_table<int, 1> t;
  auto* s = t.allocate();
  s->buffer = pool.try_acquire();
  auto id = t.id_of(*s);
  t.abandon(*s);
  CHECK_EQ(pool.available(), 0u); // still owned by the in-flight operation
  CHECK(!t.complete(id, 0));
  CHECK_EQ(pool.available(), 1u);
  CHECK_EQ(t.in_use(), 0u);
}

TEST_CASE("async-io: a retained completion resumes the waiter and keeps the buffer until the "
          "terminal one") {
  vtr::fixed_buffer_pool<64, 1> pool;
  op_table<int, 1> t;
  {
    // The awaiter finishes first: the slot is parked, then freed by the terminal completion.
    auto* s = t.allocate();
    s->buffer = pool.try_acquire();
    s->waiter = std::noop_coroutine();
    const auto id = t.id_of(*s);
    CHECK(t.complete_retained(id, 7) == s->waiter);
    CHECK(s->state == slot_state::completed);
    CHECK_EQ(s->result, 7);
    t.finish_slot(*s); // the awaiter took its result
    CHECK(s->state == slot_state::abandoned);
    CHECK_EQ(pool.available(), 0u); // still the backend's
    CHECK(!t.complete(id, 0));
    CHECK_EQ(pool.available(), 1u);
    CHECK_EQ(t.in_use(), 0u);
  }
  {
    // The terminal completion first: the awaiter's finish_slot frees it all.
    auto* s = t.allocate();
    s->buffer = pool.try_acquire();
    s->waiter = std::noop_coroutine();
    const auto id = t.id_of(*s);
    (void)t.complete_retained(id, 7);
    CHECK(!t.complete(id, 0));
    CHECK_EQ(pool.available(), 0u);
    t.finish_slot(*s);
    CHECK_EQ(pool.available(), 1u);
    CHECK_EQ(t.in_use(), 0u);
    CHECK_EQ(t.stats().stale_completions, 0u);
  }
  {
    // Abandoned before its result: the retained completion resumes nothing.
    auto* s = t.allocate();
    s->buffer = pool.try_acquire();
    const auto id = t.id_of(*s);
    t.abandon(*s);
    CHECK(!t.complete_retained(id, 7));
    CHECK_EQ(pool.available(), 0u);
    CHECK(!t.complete(id, 0));
    CHECK_EQ(pool.available(), 1u);
    CHECK_EQ(t.in_use(), 0u);
  }
}

TEST_CASE("async-io: a multishot slot stays pending across its completions and resumes each "
          "waiter registered then") {
  op_table<int, 1> t;
  auto* s = t.allocate();
  const auto id = t.id_of(*s);
  s->waiter = std::noop_coroutine();
  for (int round = 0; round < 3; ++round) { // more completions than the table has slots
    const std::coroutine_handle<> waiter = std::noop_coroutine();
    s->waiter = waiter;
    CHECK(t.more(id) == waiter);
    CHECK(s->state == slot_state::pending);
    CHECK(!s->waiter);  // taken: the next completion resumes only a waiter registered again
    CHECK(!t.more(id)); // none registered
    CHECK_EQ(t.in_use(), 1u);
  }
  CHECK_EQ(t.stats().completed, 0u);
  s->waiter = std::noop_coroutine();
  CHECK(t.complete(id, 0) == s->waiter); // the last is terminal
  CHECK(s->state == slot_state::completed);
  t.finish_slot(*s);
  CHECK_EQ(t.in_use(), 0u);
  CHECK_EQ(t.stats().stale_completions, 0u);
}

TEST_CASE("async-io: a multishot completion after its slot was freed and reused is stale") {
  op_table<int, 1> t;
  auto* s = t.allocate();
  const auto old = t.id_of(*s);
  t.abandon(*s);       // canceled: the awaiter went away
  CHECK(!t.more(old)); // abandoned: resumes nothing, the slot kept
  CHECK_EQ(t.in_use(), 1u);
  CHECK(!t.complete(old, 0)); // its last completion frees it
  auto* reused = t.allocate();
  REQUIRE(reused == s); // the one slot, a new generation
  reused->waiter = std::noop_coroutine();
  CHECK(!t.more(old)); // the old request's late completion
  CHECK_EQ(t.stats().stale_completions, 1u);
  CHECK(reused->waiter); // the new operation's waiter is untouched
  CHECK(reused->state == slot_state::pending);
}

// A toy backend: operations complete when the test calls finish_all().
namespace {
struct toy_backend;
struct toy_ops {
  using backend_type = toy_backend;
  using table_type = op_table<int, 4>;
  using params_type = int; // > 0: complete inline with this value
  using result_type = completion<std::size_t>;
  static table_type& table(toy_backend& b);
  static result<bool> submit(toy_backend& b, table_type::slot& s, const int& p);
  static void cancel(toy_backend& b, table_type::slot& s);
  static result_type finish(toy_backend&, table_type::slot& s) {
    if (s.result < 0)
      return {std::unexpected(error::canceled), std::move(s.buffer)};
    return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
  }
  static result_type fail(error e, vtr::lease&& l) { return {std::unexpected(e), std::move(l)}; }
};
struct toy_backend {
  toy_ops::table_type table;
  std::deque<std::pair<op_id, std::int64_t>> ready;
  int cancels = 0;
  bool defer = false; // record completions now, resume later (as an executor would)
  std::vector<std::coroutine_handle<>> deferred;
  bool poll() {
    bool any = false;
    while (!ready.empty()) {
      auto [id, r] = ready.front();
      ready.pop_front();
      if (auto h = table.complete(id, r)) {
        if (defer)
          deferred.push_back(h);
        else
          h.resume();
      }
      any = true;
    }
    return any;
  }
};
toy_ops::table_type& toy_ops::table(toy_backend& b) { return b.table; }
result<bool> toy_ops::submit(toy_backend& b, table_type::slot& s, const int& p) {
  if (p > 0) {
    s.result = p;
    return true;
  }
  b.ready.emplace_back(b.table.id_of(s), 11);
  return false;
}
void toy_ops::cancel(toy_backend& b, table_type::slot& s) {
  ++b.cancels;
  // Replace the pending completion with a canceled one.
  for (auto& [id, r] : b.ready)
    if (id.index == b.table.id_of(s).index)
      r = -1;
}

vtr::task<void> do_op(toy_backend& b, vtr::lease l, int inline_value, cancel_token t,
                      completion<std::size_t>* out) {
  *out = co_await vtr::io::slot_awaiter<toy_ops>(b, std::move(l), inline_value, t);
}
} // namespace

TEST_CASE("async-io: slot awaiter inline, deferred, canceled and abandoned") {
  vtr::fixed_buffer_pool<64, 4> pool;
  toy_backend b;
  completion<std::size_t> out{std::unexpected(error::io_failure), {}};

  // Inline completion: no suspension.
  vtr::start_detached(do_op(b, pool.try_acquire(), 3, {}, &out));
  CHECK(out.status && *out.status == 3);
  CHECK(!out.buffer.empty());
  out.buffer.reset();

  // Deferred completion through poll.
  out = {std::unexpected(error::io_failure), {}};
  vtr::start_detached(do_op(b, pool.try_acquire(), 0, {}, &out));
  CHECK(!out.status && out.status.error() == error::io_failure); // not yet
  b.poll();
  CHECK(out.status && *out.status == 11);
  out.buffer.reset();

  // Cancel while pending.
  cancel_source src;
  vtr::start_detached(do_op(b, pool.try_acquire(), 0, src.token(), &out));
  src.request_cancel();
  CHECK_EQ(b.cancels, 1);
  b.poll();
  CHECK(!out.status && out.status.error() == error::canceled);
  CHECK(!out.buffer.empty());
  out.buffer.reset();

  // Abandon: destroy the coroutine while the operation is pending.
  {
    auto t = do_op(b, pool.try_acquire(), 0, {}, &out);
    t.handle().resume();
    CHECK_EQ(pool.available(), 3u);
  } // frame destroyed here
  CHECK_EQ(b.cancels, 2);
  CHECK_EQ(pool.available(), 3u); // buffer still owned by the operation
  CHECK_EQ(b.table.in_use(), 1u);
  b.poll(); // terminal completion
  CHECK_EQ(pool.available(), 4u);
  CHECK_EQ(b.table.in_use(), 0u);
  CHECK_EQ(b.table.stats().abandoned, 1u);

  // Completed but never resumed: destroyed between the completion and the resumption.
  // The slot and its buffer leaked (the slot stayed `completed` forever).
  b.defer = true;
  {
    auto t = do_op(b, pool.try_acquire(), 0, {}, &out);
    t.handle().resume();
    b.poll();
    CHECK_EQ(b.deferred.size(), 1u);
    CHECK_EQ(b.table.in_use(), 1u);
  } // frame destroyed here
  b.deferred.clear();
  CHECK_EQ(b.table.in_use(), 0u);
  CHECK_EQ(pool.available(), 4u);
  CHECK_EQ(b.cancels, 2); // nothing to cancel
}

namespace {
// The kind a failure was thrown as, by name, or "none" when nothing was thrown.
const char* kind_of_throw(void (*fn)(error), error e) {
  void (*volatile call)(error) = fn; // the compiler cannot see the throw, nor drop a handler
  try {
    call(e);
  } catch (const vtr::connection_failure&) {
    return "connection_failure";
  } catch (const vtr::state_conflict&) {
    return "state_conflict";
  } catch (const vtr::invalid_argument&) {
    return "invalid_argument";
  } catch (const vtr::out_of_space&) {
    return "out_of_space";
  } catch (const vtr::malformed_data&) {
    return "malformed_data";
  } catch (const vtr::protocol_failure&) {
    return "protocol_failure";
  } catch (const vtr::authentication_failure&) {
    return "authentication_failure";
  } catch (const vtr::io_failure& f) {
    return f.code() == e ? "io_failure" : "io_failure with another code";
  }
  return "none";
}
void raise_it(error e) { raise_failure(e); }
} // namespace

TEST_CASE("async-io: raise_failure throws each code as the kind decision 0096 item 10 gives it") {
  struct row {
    error code;
    std::string_view kind;
  };
  const row rows[] = {
      {error::canceled, "state_conflict"},
      {error::connection_reset, "connection_failure"},
      {error::connection_refused, "connection_failure"},
      {error::connection_aborted, "connection_failure"},
      {error::timed_out, "connection_failure"},
      {error::not_connected, "state_conflict"},
      {error::already_connected, "state_conflict"},
      {error::address_in_use, "state_conflict"},
      {error::address_unavailable, "invalid_argument"},
      {error::network_unreachable, "connection_failure"},
      {error::host_unreachable, "connection_failure"},
      {error::no_buffer_space, "out_of_space"},
      {error::message_too_long, "invalid_argument"},
      {error::invalid_argument, "invalid_argument"},
      {error::closed, "state_conflict"},
      {error::unsupported, "invalid_argument"},
      {error::io_failure, "io_failure"},
      {error::malformed, "malformed_data"},
      {error::protocol_violation, "protocol_failure"},
      {error::authentication, "authentication_failure"},
      {error::not_found, "state_conflict"},
      {error::exists, "state_conflict"},
      {error::not_empty, "state_conflict"},
      {error::read_only, "state_conflict"},
      {error::no_space, "out_of_space"},
      {error::out_of_range, "invalid_argument"},
  };
  CHECK_EQ(std::size(rows), static_cast<std::size_t>(error::out_of_range)); // every code
  for (const auto& r : rows) {
    CHECK_EQ(std::string_view(kind_of_throw(&raise_it, r.code)), r.kind);
    // The code travels with the kind.
    try {
      raise_it(r.code);
    } catch (const vtr::failure& f) {
      CHECK(f.code() == r.code);
      CHECK(f.domain() == nullptr);
      // testing::kind_of finds the same kind, and name_of spells it as the class is.
      CHECK_EQ(std::string_view(testing::name_of(testing::kind_of(f))), r.kind);
    }
  }
  CHECK_EQ(std::string_view(testing::name_of(testing::thrown::none)), std::string_view("none"));
  // A value outside the enum is an io_failure carrying it.
  CHECK_EQ(std::string_view(kind_of_throw(&raise_it, static_cast<error>(200))),
           std::string_view("io_failure"));
}

namespace {
void raise_block(error e) { raise_block_failure(e); }
} // namespace

TEST_CASE("async-io: raise_block_failure throws a device's failure as io_failure with its code, "
          "and the rest as raise_failure does") {
  // The device failing, however it failed: io_failure, the code kept.
  for (error e : {error::io_failure, error::timed_out, error::not_connected,
                  error::connection_reset, error::malformed, error::host_unreachable})
    CHECK_EQ(std::string_view(kind_of_throw(&raise_block, e)), std::string_view("io_failure"));
  struct row {
    error code;
    std::string_view kind;
  };
  const row rows[] = {
      {error::closed, "state_conflict"},        {error::read_only, "state_conflict"},
      {error::canceled, "state_conflict"},      {error::invalid_argument, "invalid_argument"},
      {error::unsupported, "invalid_argument"}, {error::out_of_range, "invalid_argument"},
      {error::no_space, "out_of_space"},        {error::no_buffer_space, "out_of_space"},
  };
  for (const auto& r : rows)
    CHECK_EQ(std::string_view(kind_of_throw(&raise_block, r.code)), r.kind);
}

TEST_CASE("async-io: a write to a read-only block device is refused with read_only, before its "
          "range") {
  vtr::fixed_buffer_pool<1024, 1> pool;
  vtr::lease data = pool.try_acquire();
  data.append(512);
  block_geometry g{.block_size = 512, .block_count = 8, .max_transfer_blocks = 8};
  CHECK(check_block_write(g, 0, data).has_value());
  g.read_only = true;
  CHECK(check_block_write(g, 0, data).error() == error::read_only);
  CHECK(check_block_write(g, 100, data).error() == error::read_only); // also past the end
}

TEST_CASE("async-io: the value codes of every operation, a datagram socket and an accept") {
  for (int v = 1; v <= static_cast<int>(error::out_of_range); ++v) {
    const auto e = static_cast<error>(v);
    const bool common = e == error::canceled || e == error::no_buffer_space;
    CHECK_EQ(is_outcome(e), common);
    CHECK_EQ(is_datagram_outcome(e), common || e == error::connection_refused ||
                                         e == error::host_unreachable ||
                                         e == error::network_unreachable);
    CHECK_EQ(is_accept_outcome(e), common || e == error::closed || e == error::connection_aborted ||
                                       e == error::connection_reset);
  }
}

TEST_CASE("async-io: raise_failures returns values and throws failures, the lease released") {
  vtr::fixed_buffer_pool<64, 1> pool;
  auto value =
      raise_failures(completion<std::size_t>{std::unexpected(error::canceled), pool.try_acquire()});
  CHECK(!value.status && value.status.error() == error::canceled);
  CHECK(!value.buffer.empty());
  value.buffer.reset();
  bool thrown = false;
  // Named and outside the try, so only raise_failures can have released its lease.
  completion<std::size_t> failed{std::unexpected(error::connection_reset), pool.try_acquire()};
  try {
    (void)raise_failures(std::move(failed));
  } catch (const vtr::connection_failure& f) {
    thrown = f.code() == error::connection_reset;
    CHECK_EQ(pool.available(), 1u); // released before the throw
  }
  CHECK(thrown);
  CHECK(raise_failures(outcome<int>{7}).value_or(0) == 7);
  CHECK(raise_failures(outcome<int>{std::unexpected(error::host_unreachable)}, &is_datagram_outcome)
            .error() == error::host_unreachable);
  thrown = false;
  try {
    (void)raise_failures(outcome<int>{std::unexpected(error::closed)});
  } catch (const vtr::state_conflict& f) {
    thrown = f.code() == error::closed;
  }
  CHECK(thrown);
}

namespace {
// toy_ops converted (decision 0096): a negative parameter completes inline with that code,
// 1000 is refused by submit with closed; host_unreachable is its one extra value.
struct raising_toy_ops : toy_ops {
  static result<bool> submit(toy_backend& b, table_type::slot& s, const int& p) {
    if (p == 1000)
      return std::unexpected(error::closed);
    if (p < 0) {
      s.result = p;
      return true;
    }
    return toy_ops::submit(b, s, p);
  }
  static result_type finish(toy_backend&, table_type::slot& s) {
    if (s.result < 0)
      return {std::unexpected(static_cast<error>(-s.result)), std::move(s.buffer)};
    return {static_cast<std::size_t>(s.result), std::move(s.buffer)};
  }
  static constexpr bool outcome(error e) noexcept { return e == error::host_unreachable; }
};
static_assert(raising_policy<raising_toy_ops> && !raising_policy<toy_ops>);
static_assert(noexcept(std::declval<slot_awaiter<toy_ops>&>().await_resume()));
static_assert(!noexcept(std::declval<slot_awaiter<raising_toy_ops>&>().await_resume()));

struct op_seen {
  completion<std::size_t> c{std::unexpected(error::io_failure), {}};
  const char* kind = "none";
  error code{};
};
vtr::task<void> do_raising(toy_backend& b, vtr::lease buffer, int param, cancel_token t,
                           op_seen* out) {
  try {
    out->c = co_await slot_awaiter<raising_toy_ops>(b, std::move(buffer), param, t);
  } catch (const vtr::connection_failure& f) {
    out->kind = "connection_failure";
    out->code = f.code();
  } catch (const vtr::state_conflict& f) {
    out->kind = "state_conflict";
    out->code = f.code();
  }
}
} // namespace

TEST_CASE("async-io: a converted slot awaiter throws failures and returns values, the slot and "
          "lease released") {
  vtr::fixed_buffer_pool<64, 2> pool;
  toy_backend backend;
  {
    op_seen s;
    vtr::start_detached(do_raising(backend, pool.try_acquire(),
                                   -static_cast<int>(error::connection_reset), {}, &s));
    CHECK_EQ(std::string_view(s.kind), std::string_view("connection_failure"));
    CHECK(s.code == error::connection_reset);
    CHECK_EQ(pool.available(), 2u);
    CHECK_EQ(backend.table.in_use(), 0u);
  }
  {
    op_seen s; // refused at submit: thrown, the lease back
    vtr::start_detached(do_raising(backend, pool.try_acquire(), 1000, {}, &s));
    CHECK_EQ(std::string_view(s.kind), std::string_view("state_conflict"));
    CHECK(s.code == error::closed);
    CHECK_EQ(pool.available(), 2u);
    CHECK_EQ(backend.table.in_use(), 0u);
  }
  {
    op_seen s; // the operation's own value
    vtr::start_detached(do_raising(backend, pool.try_acquire(),
                                   -static_cast<int>(error::host_unreachable), {}, &s));
    CHECK_EQ(std::string_view(s.kind), std::string_view("none"));
    CHECK(!s.c.status && s.c.status.error() == error::host_unreachable);
    CHECK(!s.c.buffer.empty());
  }
  {
    op_seen s; // cancellation, while pending: a value, the lease back in the completion
    cancel_source src;
    vtr::start_detached(do_raising(backend, pool.try_acquire(), 0, src.token(), &s));
    src.request_cancel();
    backend.poll();
    CHECK_EQ(std::string_view(s.kind), std::string_view("none"));
    CHECK(!s.c.status && s.c.status.error() == error::canceled);
    CHECK(!s.c.buffer.empty());
  }
  CHECK_EQ(pool.available(), 2u);
  {
    op_seen s; // exhaustion the caller waits out: a value
    vtr::start_detached(
        do_raising(backend, vtr::lease{}, -static_cast<int>(error::no_buffer_space), {}, &s));
    CHECK_EQ(std::string_view(s.kind), std::string_view("none"));
    CHECK(!s.c.status && s.c.status.error() == error::no_buffer_space);
  }
}

namespace {
// raising_toy_ops with a block device's policy (block_failures): no extra value, and the
// failures thrown through raise_block_failure.
struct block_toy_ops : raising_toy_ops, block_failures {
  using block_failures::outcome;
  using block_failures::raise;
};
static_assert(raising_policy<block_toy_ops>);
vtr::task<void> do_block_toy(toy_backend& b, vtr::lease buffer, int param, op_seen* out) {
  try {
    out->c = co_await slot_awaiter<block_toy_ops>(b, std::move(buffer), param, {});
  } catch (const vtr::io_failure& f) {
    out->kind = "io_failure";
    out->code = f.code();
  } catch (const vtr::failure& f) {
    out->kind = "another kind";
    out->code = f.code();
  }
}
} // namespace

TEST_CASE("async-io: a slot awaiter whose policy declares raise throws through it") {
  vtr::fixed_buffer_pool<64, 2> pool;
  toy_backend backend;
  op_seen s; // raise_failure would make timed_out a connection_failure
  vtr::start_detached(
      do_block_toy(backend, pool.try_acquire(), -static_cast<int>(error::timed_out), &s));
  CHECK_EQ(std::string_view(s.kind), std::string_view("io_failure"));
  CHECK(s.code == error::timed_out);
  CHECK_EQ(pool.available(), 2u);
  CHECK_EQ(backend.table.in_use(), 0u);
  op_seen h; // block_failures keeps no extra value: host_unreachable throws
  vtr::start_detached(
      do_block_toy(backend, pool.try_acquire(), -static_cast<int>(error::host_unreachable), &h));
  CHECK_EQ(std::string_view(h.kind), std::string_view("io_failure"));
}

TEST_CASE("async-io: addresses") {
  auto a = ipv4_address::from_octets(224, 0, 0, 251);
  CHECK(a.is_multicast());
  auto m = mac_address::for_ipv4_multicast(a);
  CHECK(m == mac_address{{0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb}});
  char buf[16];
  auto n = format(ipv4_address::from_octets(192, 168, 100, 5), buf);
  CHECK_EQ(std::string_view(buf, n), "192.168.100.5");
}

TEST_CASE("async-io: a MAC address formats as six pairs of lower-case digits") {
  char buf[17];
  const auto n = format(mac_address{{0x02, 0x00, 0x5e, 0xff, 0x53, 0x0a}}, buf);
  CHECK_EQ(std::string_view(buf, n), "02:00:5e:ff:53:0a");
}

TEST_CASE("async-io: an IPv4 endpoint formats within its bound, at both port limits") {
  char buf[ipv4_endpoint::text_max];
  auto n = format(ipv4_endpoint{ipv4_address::broadcast(), 65535}, buf);
  CHECK_EQ(std::string_view(buf, n), "255.255.255.255:65535");
  CHECK_EQ(n, ipv4_endpoint::text_max);
  n = format(ipv4_endpoint{ipv4_address::any(), 0}, buf);
  CHECK_EQ(std::string_view(buf, n), "0.0.0.0:0");
}

TEST_CASE("async-io: an address's text is an object, ended by a zero at its longest too") {
  const ipv4_address printer = ipv4_address::from_octets(10, 0, 0, 7);
  CHECK_EQ(std::string_view(text(printer).c_str()), "10.0.0.7");
  CHECK_EQ(std::string_view(text(ipv4_endpoint{printer, 80})), "10.0.0.7:80");
  CHECK_EQ(std::string_view(text(mac_address{{2, 0, 0, 0, 0, 9}})), "02:00:00:00:00:09");
  const auto longest =
      vtr::io::ipv6_address::from_groups(0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 1, 0xffff);
  const text both(vtr::io::ipv6_endpoint{longest, 65535});
  CHECK_EQ(std::string_view(both), "[ffff:ffff:ffff:ffff:ffff:ffff:1:ffff]:65535");
  CHECK_EQ(std::string_view(both.c_str()), std::string_view(both));
}

TEST_CASE("async-io: endpoints compare by address, then port") {
  const ipv4_endpoint a{ipv4_address::from_octets(10, 0, 0, 1), 80};
  const ipv4_endpoint b{ipv4_address::from_octets(10, 0, 0, 1), 81};
  const ipv4_endpoint c{ipv4_address::from_octets(10, 0, 0, 2), 1};
  CHECK(a < b);
  CHECK(b < c);
  CHECK(a == ipv4_endpoint(a.address(), a.port()));
  static_assert(endpoint<ipv4_endpoint>);
  static_assert(sizeof(ipv4_endpoint) == 8); // the layout of the two-field struct it replaced
}

namespace {
std::string written(const ipv6_address& a) {
  char buf[46];
  return {buf, format(a, buf)};
}
} // namespace

TEST_CASE("async-io: IPv6 addresses format as RFC 5952 says") {
  // 4.1 no leading zeros; 4.2.1 the longest run; 4.2.2 not one group; 4.2.3 the first of
  // equal runs; 4.3 lower case; 5 mapped IPv4.
  CHECK_EQ(written(ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 2, 1)), "2001:db8::2:1");
  CHECK_EQ(written(ipv6_address::from_groups(0x2001, 0xdb8, 0, 1, 1, 1, 1, 1)),
           "2001:db8:0:1:1:1:1:1");
  CHECK_EQ(written(ipv6_address::from_groups(0x2001, 0, 0, 1, 0, 0, 0, 1)), "2001:0:0:1::1");
  CHECK_EQ(written(ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 1, 0, 0, 1)),
           "2001:db8::1:0:0:1");
  CHECK_EQ(written(ipv6_address::from_groups(0x2001, 0xDB8, 0xABCD, 0x12, 0, 0, 0, 0)),
           "2001:db8:abcd:12::");
  CHECK_EQ(written(ipv6_address::any()), "::");
  CHECK_EQ(written(ipv6_address::loopback()), "::1");
  CHECK_EQ(written(ipv6_address::mapped(ipv4_address::from_octets(192, 0, 2, 1))),
           "::ffff:192.0.2.1");
  CHECK_EQ(written(ipv6_address::from_groups(0xfe80, 0, 0, 0, 0x0200, 0x5eff, 0xfe00, 0x5301)),
           "fe80::200:5eff:fe00:5301");
  // The longest text, and the endpoint bound.
  const auto big =
      ipv6_address::from_groups(0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff);
  CHECK_EQ(written(big).size(), 39u);
  char buf[ipv6_endpoint::text_max];
  auto n = format(ipv6_endpoint{ipv6_address::mapped(ipv4_address::broadcast()), 65535}, buf);
  CHECK_EQ(std::string_view(buf, n), "[::ffff:255.255.255.255]:65535");
  n = format(ipv6_endpoint{big, 65535}, buf);
  CHECK(n <= ipv6_endpoint::text_max);
}

TEST_CASE("async-io: IPv6 and IPv4 text parses, and malformed text does not") {
  CHECK(parse_ipv6("2001:db8::2:1") == ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 2, 1));
  CHECK(parse_ipv6("::") == ipv6_address::any());
  CHECK(parse_ipv6("::1") == ipv6_address::loopback());
  CHECK(parse_ipv6("1::") == ipv6_address::from_groups(1, 0, 0, 0, 0, 0, 0, 0));
  CHECK(parse_ipv6("2001:DB8:0:0:8:800:200C:417A") ==
        ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 8, 0x800, 0x200c, 0x417a));
  CHECK(parse_ipv6("::ffff:192.0.2.1") ==
        ipv6_address::mapped(ipv4_address::from_octets(192, 0, 2, 1)));
  CHECK(parse_ipv6("1:2:3:4:5:6:1.2.3.4") ==
        ipv6_address::from_groups(1, 2, 3, 4, 5, 6, 0x0102, 0x0304));
  CHECK(parse_ipv6("1:2:3:4:5:6:7::") == ipv6_address::from_groups(1, 2, 3, 4, 5, 6, 7, 0));
  for (std::string_view bad :
       {"", ":", ":::", "1", "1:2:3:4:5:6:7", "1:2:3:4:5:6:7:8:9", "1::2::3",
        ":1::", "1:", "::1:", "12345::", "g::", "1:2:3:4:5:6:7:1.2.3.4", "::1.2.3", "::1.2.3.4:5",
        "1:2:3:4:5:6:7:8::", "[::1]", "fe80::1%eth0"})
    CHECK(!parse_ipv6(bad).has_value());
  // Every address prints and parses back.
  for (const auto& a :
       {ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 1, 0, 0, 1), ipv6_address::all_nodes(),
        ipv6_address::loopback(), ipv6_address::mapped(ipv4_address::from_octets(10, 1, 2, 3))})
    CHECK(parse_ipv6(written(a)) == a);
  CHECK(parse_ipv4("192.168.100.5") == ipv4_address::from_octets(192, 168, 100, 5));
  CHECK(parse_ipv4("0.0.0.0") == ipv4_address::any());
  for (std::string_view bad : {"", "1.2.3", "1.2.3.4.5", "256.1.1.1", "01.2.3.4", "1.2.3.4 ",
                               "1..2.3", "a.b.c.d", "1.2.3.-4", "1234.1.1.1"})
    CHECK(!parse_ipv4(bad).has_value());
}

TEST_CASE("async-io: IPv6 address classes, groups, mapping and prefixes") {
  const auto ll = *parse_ipv6("fe80::200:5eff:fe00:5301");
  CHECK(ll.is_link_local());
  CHECK(!parse_ipv6("fec0::1")->is_link_local());
  CHECK(ipv6_address::all_nodes().is_multicast());
  CHECK_EQ(ipv6_address::all_nodes().multicast_scope(), 2u);
  CHECK(ipv6_address::solicited_node(ll) == *parse_ipv6("ff02::1:ff00:5301"));
  CHECK(mac_address::for_ipv6_multicast(ipv6_address::solicited_node(ll)) ==
        mac_address{{0x33, 0x33, 0xff, 0x00, 0x53, 0x01}});
  const auto m = ipv6_address::mapped(ipv4_address::from_octets(10, 0, 0, 1));
  CHECK(m.is_v4_mapped());
  CHECK(!ll.is_v4_mapped());
  CHECK(m.v4() == ipv4_address::from_octets(10, 0, 0, 1));
  const ipv6_endpoint e(ipv4_endpoint{ipv4_address::from_octets(10, 0, 0, 1), 80});
  CHECK(e.is_v4());
  CHECK(e.v4() == ipv4_endpoint(ipv4_address::from_octets(10, 0, 0, 1), 80));
  const auto p = *parse_ipv6("2001:db8:abcd:12::1");
  CHECK(p.matches(*parse_ipv6("2001:db8:abcd:12::"), 64));
  CHECK(p.matches(*parse_ipv6("2001:db8:abcd::"), 48));
  CHECK(!p.matches(*parse_ipv6("2001:db8:abcd:13::"), 64));
  CHECK(p.matches(*parse_ipv6("2001:db8:abcd:13::"), 63)); // 0x12 and 0x13 differ in bit 64
  CHECK(!p.matches(*parse_ipv6("2001:db8:abcd:13::"), 64));
  CHECK(p.matches(ipv6_address::any(), 0));
  CHECK(p.matches(p, 128));
  CHECK(!p.matches(*parse_ipv6("2001:db8:abcd:12::0"), 128));
  CHECK(p.matches(*parse_ipv6("2001:db8:abcd:12::0"), 127));
  CHECK(!p.matches(*parse_ipv6("2001:db8:abcd:12::"), 128));
}

TEST_CASE("async-io: every error has its own name") {
  std::string_view seen[32];
  int n = 0;
  for (int v = static_cast<int>(error::canceled); v <= static_cast<int>(error::io_failure); ++v) {
    const auto s = to_string(static_cast<error>(v));
    CHECK(s != "unknown");
    for (int i = 0; i < n; ++i)
      CHECK(seen[i] != s);
    seen[n++] = s;
  }
  CHECK(to_string(static_cast<error>(200)) == "unknown");
}

namespace {
// Takes at most three bytes a write and fails once `budget` bytes are taken; records what
// it took. Has no write_gather, so write_all_gather sends range by range.
struct trickle_stream {
  std::size_t budget = 7;
  std::string taken;
  std::vector<write_mode> modes = {}; // of each write
  testing::ready<completion<std::size_t>> read(vtr::lease l, cancel_token = {}) {
    return {{std::unexpected(error::io_failure), std::move(l)}};
  }
  testing::ready<completion<std::size_t>> write(vtr::lease l, cancel_token = {},
                                                write_mode how = vtr::io::write) {
    modes.push_back(how);
    if (budget == 0)
      return {{std::unexpected(error::connection_reset), std::move(l)}};
    const std::size_t n = std::min({std::size_t{l.size()}, budget, std::size_t{3}});
    for (std::size_t i = 0; i < n; ++i)
      taken.push_back(static_cast<char>(l.bytes()[i]));
    budget -= n;
    return {{n, std::move(l)}};
  }
  result<void> shutdown_write() noexcept { return {}; }
  void close() noexcept {}
};
static_assert(byte_stream<trickle_stream> && !gather_write_stream<trickle_stream>);

vtr::task<void> gather_into(trickle_stream& s, vtr::lease l, completion<std::size_t>* out,
                            write_mode how = vtr::io::write) {
  *out = co_await write_all_gather(s, std::move(l), {}, how);
}
} // namespace

TEST_CASE("async-io: write_all_gather without write_gather gives every range but the last with "
          "io::more") {
  const auto range = [](std::string_view s) { return std::as_bytes(std::span(s)); };
  for (const write_mode how : {vtr::io::write, vtr::io::flush, vtr::io::more}) {
    vtr::fixed_buffer_pool<1024, 1> pool;
    trickle_stream s{100, {}};
    auto g = pool.try_acquire();
    REQUIRE(gather::begin(g));
    REQUIRE(gather::add_copy(g, range("ab")));
    REQUIRE(gather::add_borrowed(g, range("cdefg"))); // two writes of three bytes at most
    REQUIRE(gather::add_copy(g, range("hijk")));      // likewise
    completion<std::size_t> out{std::unexpected(error::io_failure), {}};
    vtr::start_detached(gather_into(s, std::move(g), &out, how));
    CHECK_EQ(s.taken, "abcdefghijk");
    REQUIRE(s.modes.size() == 5u);
    for (std::size_t i = 0; i < 5; ++i)
      CHECK(s.modes[i] == (i < 3 ? vtr::io::more : how));
  }
}

// M3 review M3N-7: the range-by-range path sends every byte in order, and on an error the
// table stands exactly past the bytes taken (partial writes within a range included).
TEST_CASE("async-io: write_all_gather without write_gather: partial writes and an error") {
  vtr::fixed_buffer_pool<1024, 2> pool;
  static const char body[] = "efghij";
  const auto range = [](std::string_view s) {
    return std::as_bytes(std::span<const char>(s.data(), s.size()));
  };
  for (const std::size_t budget : {std::size_t{100}, std::size_t{7}, std::size_t{4}}) {
    trickle_stream s{budget, {}};
    auto g = pool.try_acquire();
    REQUIRE(gather::begin(g));
    REQUIRE(gather::add_copy(g, range("abcd")));
    REQUIRE(gather::add_borrowed(g, range(std::string_view(body, 6))));
    REQUIRE(gather::add_copy(g, range("k")));
    completion<std::size_t> out{std::unexpected(error::io_failure), {}};
    vtr::start_detached(gather_into(s, std::move(g), &out));
    const std::size_t sent = std::min<std::size_t>(budget, 11);
    CHECK_EQ(s.taken, std::string("abcdefghijk").substr(0, sent));
    if (budget >= 11) {
      CHECK(out.status && *out.status == 11);
    } else {
      CHECK(!out.status && out.status.error() == error::connection_reset);
    }
    CHECK_EQ(gather::remaining(out.buffer), 11 - sent);
    out.buffer.reset();
  }
}

namespace {
// A timer service whose sleeps are completed by hand: the one in flight is held.
struct manual_timers {
  vtr::time::instant asked_at{};
  cancel_token asked_token{};
  std::coroutine_handle<> waiter{};
  result<void> outcome{};
  unsigned sleeps = 0;
  vtr::time::instant now() const noexcept { return {}; }
  struct sleep_awaiter {
    manual_timers* t;
    bool await_ready() noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) noexcept { t->waiter = h; }
    result<void> await_resume() noexcept { return t->outcome; }
  };
  sleep_awaiter sleep_until(vtr::time::instant at, cancel_token tok) {
    ++sleeps;
    asked_at = at;
    asked_token = tok;
    return {this};
  }
  struct deadline {
    deadline(manual_timers&, cancel_source&, vtr::time::instant) noexcept {}
  };
  void complete(result<void> r) {
    outcome = r;
    std::exchange(waiter, {}).resume();
  }
};
static_assert(timer_service<manual_timers>);

vtr::task<void> pause_then_count(manual_timers& t, vtr::time::instant at, cancel_token tok,
                                 int* passes) {
  co_await pause_until(t, at, tok);
  ++*passes;
}
} // namespace

TEST_CASE("async-io: pause_until is the service's sleep, suspended until it ends either way") {
  // The wait after a failure (decision 0093): it suspends on the service's own sleep,
  // passes the instant and token through, and ends with no result on expiry or on
  // cancellation alike (the caller checks its token).
  static_assert(sizeof(decltype(pause_until(std::declval<manual_timers&>(), vtr::time::instant{},
                                            cancel_token{}))) ==
                sizeof(manual_timers::sleep_awaiter));
  static_assert(std::is_void_v<decltype(pause_until(std::declval<manual_timers&>(),
                                                    vtr::time::instant{}, cancel_token{})
                                            .await_resume())>);
  manual_timers t;
  cancel_source src;
  int passes = 0;
  vtr::start_detached(pause_then_count(t, vtr::time::instant{42}, src.token(), &passes));
  CHECK_EQ(t.sleeps, 1u);
  CHECK(t.asked_at == vtr::time::instant{42});
  CHECK_EQ(passes, 0); // suspended: nothing ran past the wait
  REQUIRE(static_cast<bool>(t.waiter));
  t.complete({});
  CHECK_EQ(passes, 1);
  vtr::start_detached(pause_then_count(t, vtr::time::instant{43}, src.token(), &passes));
  CHECK_EQ(passes, 1);
  CHECK(!t.asked_token.requested());
  src.request_cancel(); // the token passed through is the caller's
  CHECK(t.asked_token.requested());
  t.complete(std::unexpected(error::canceled));
  CHECK_EQ(passes, 2);
}

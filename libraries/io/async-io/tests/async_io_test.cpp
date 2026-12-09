#include <vtr/coro/detached.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/completion.hpp>
#include <vtr/io/op_table.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

#include <coroutine>
#include <deque>
#include <string_view>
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

TEST_CASE("async-io: addresses") {
  auto a = ipv4_address::from_octets(224, 0, 0, 251);
  CHECK(a.is_multicast());
  auto m = mac_address::for_ipv4_multicast(a);
  CHECK(m == mac_address{{0x01, 0x00, 0x5e, 0x00, 0x00, 0xfb}});
  char buf[16];
  auto n = format(ipv4_address::from_octets(192, 168, 100, 5), buf);
  CHECK_EQ(std::string_view(buf, n), "192.168.100.5");
}

TEST_CASE("async-io: an IPv4 endpoint formats within its bound, at both port limits") {
  char buf[ipv4_endpoint::text_max];
  auto n = format(ipv4_endpoint{ipv4_address::broadcast(), 65535}, buf);
  CHECK_EQ(std::string_view(buf, n), "255.255.255.255:65535");
  CHECK_EQ(n, ipv4_endpoint::text_max);
  n = format(ipv4_endpoint{ipv4_address::any(), 0}, buf);
  CHECK_EQ(std::string_view(buf, n), "0.0.0.0:0");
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

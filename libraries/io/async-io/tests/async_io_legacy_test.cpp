// io::legacy_stream and its siblings (vtr/io/legacy.hpp) over the converted test doubles,
// and the doubles themselves (testing/failing.hpp, testing/scripted_stream.hpp): what
// throws, what stays a value, and the old form a caller not yet converted sees.
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/block_contract.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

#include <string_view>
#include <utility>

using namespace vtr::io;

namespace {

using scripted = testing::scripted_stream<true, 64>;
using legacy_scripted = legacy_stream<scripted>;
static_assert(byte_stream<legacy_scripted> && !converted_stream<legacy_scripted>);
static_assert(owned_write_stream<legacy_scripted> && abortable_stream<legacy_scripted>);
static_assert(stream_listener<legacy_listener<testing::failing_listener>>);
static_assert(std::same_as<legacy_listener<testing::failing_listener>::stream_type,
                           legacy_stream<testing::failing_stream>>);

vtr::task<void> read_into(legacy_scripted& s, vtr::lease buffer, completion<std::size_t>* out) {
  *out = co_await s.read(std::move(buffer));
}
vtr::task<void> write_into(legacy_scripted& s, vtr::lease buffer, completion<std::size_t>* out) {
  *out = co_await s.write(std::move(buffer));
}
vtr::task<void> owned_into(legacy_scripted& s, vtr::lease buffer, completion<std::size_t>* out) {
  *out = co_await s.write_owned(std::move(buffer));
}

// What a converted operation did: its value, or the kind and code it threw.
struct seen {
  completion<std::size_t> c{std::unexpected(error::io_failure), {}};
  const char* kind = "none";
  error code{};
};
vtr::task<void> converted_read(scripted& s, vtr::lease buffer, seen* out) {
  try {
    out->c = co_await s.read(std::move(buffer));
  } catch (const vtr::connection_failure& f) {
    out->kind = "connection_failure";
    out->code = f.code();
  } catch (const vtr::state_conflict& f) {
    out->kind = "state_conflict";
    out->code = f.code();
  }
}
vtr::task<void> converted_write(scripted& s, vtr::lease buffer, seen* out) {
  try {
    out->c = co_await s.write(std::move(buffer));
  } catch (const vtr::connection_failure& f) {
    out->kind = "connection_failure";
    out->code = f.code();
  } catch (const vtr::state_conflict& f) {
    out->kind = "state_conflict";
    out->code = f.code();
  }
}

} // namespace

TEST_CASE("async-io: the scripted stream throws a failed read and write, the lease released") {
  vtr::fixed_buffer_pool<64, 2> pool;
  scripted s;
  seen r;
  vtr::start_detached(converted_read(s, pool.try_acquire(), &r));
  s.fail_reads(error::connection_reset);
  s.poll();
  CHECK_EQ(std::string_view(r.kind), std::string_view("connection_failure"));
  CHECK(r.code == error::connection_reset);
  CHECK_EQ(pool.available(), 2u);
  seen w;
  vtr::start_detached(converted_write(s, pool.try_acquire(), &w));
  s.fail_write(error::timed_out);
  s.poll();
  CHECK_EQ(std::string_view(w.kind), std::string_view("connection_failure"));
  CHECK(w.code == error::timed_out);
  CHECK_EQ(pool.available(), 2u);
}

TEST_CASE("async-io: the scripted stream refuses a write after shutdown and anything after "
          "close as closed") {
  vtr::fixed_buffer_pool<64, 2> pool;
  scripted s;
  s.shutdown_write();
  seen w;
  vtr::start_detached(converted_write(s, pool.try_acquire(), &w));
  CHECK_EQ(std::string_view(w.kind), std::string_view("state_conflict"));
  CHECK(w.code == error::closed);
  CHECK_EQ(pool.available(), 2u);
  s.close();
  seen r;
  vtr::start_detached(converted_read(s, pool.try_acquire(), &r));
  CHECK_EQ(std::string_view(r.kind), std::string_view("state_conflict"));
  CHECK(r.code == error::closed);
  bool thrown = false;
  try {
    s.shutdown_write();
  } catch (const vtr::state_conflict& f) {
    thrown = f.code() == error::closed;
  }
  CHECK(thrown);
}

TEST_CASE("async-io: a legacy stream returns a thrown failure as its code with an empty "
          "lease") {
  vtr::fixed_buffer_pool<64, 2> pool;
  legacy_scripted s{scripted{}};
  completion<std::size_t> got{std::unexpected(error::io_failure), {}};
  vtr::start_detached(read_into(s, pool.try_acquire(), &got));
  s.feed("ab"); // the double's own controls stay reachable
  s.poll();
  CHECK(got.status && *got.status == 2);
  CHECK(!got.buffer.empty());
  got.buffer.reset();
  vtr::start_detached(read_into(s, pool.try_acquire(), &got));
  s.fail_reads(error::connection_reset);
  s.poll();
  CHECK(!got.status && got.status.error() == error::connection_reset);
  CHECK(got.buffer.empty());
  CHECK_EQ(pool.available(), 2u); // back in the pool when the failure was thrown
}

TEST_CASE("async-io: a legacy stream passes values through and reports the converted "
          "stream's closed codes") {
  vtr::fixed_buffer_pool<64, 2> pool;
  legacy_scripted s{scripted{}};
  s.auto_writes = true;
  completion<std::size_t> got{std::unexpected(error::io_failure), {}};
  auto out = pool.try_acquire();
  out.append(3);
  vtr::start_detached(write_into(s, std::move(out), &got));
  s.poll();
  CHECK(got.status && *got.status == 3);
  CHECK(!got.buffer.empty());
  got.buffer.reset();
  CHECK(s.shutdown_write().has_value());
  vtr::start_detached(owned_into(s, pool.try_acquire(), &got));
  CHECK(!got.status && got.status.error() == error::closed);
  CHECK(got.buffer.empty());
  s.close();
  const auto again = s.shutdown_write();
  CHECK(!again && again.error() == error::closed);
  CHECK_EQ(pool.available(), 2u);
}

namespace {
vtr::task<void> accept_into(legacy_listener<testing::failing_listener>& listener,
                            result<legacy_stream<testing::failing_stream>>* out) {
  *out = co_await listener.accept();
}
} // namespace

TEST_CASE("async-io: a legacy listener returns accept's values and its thrown failures as "
          "codes") {
  legacy_listener<testing::failing_listener> listener{testing::failing_listener{}};
  result<legacy_stream<testing::failing_stream>> got{std::unexpected(error::io_failure)};
  vtr::start_detached(accept_into(listener, &got)); // no_buffer_space: a value already
  CHECK(!got && got.error() == error::no_buffer_space);
  listener.err = error::timed_out; // thrown as connection_failure by the converted listener
  vtr::start_detached(accept_into(listener, &got));
  CHECK(!got && got.error() == error::timed_out);
  CHECK_EQ(listener.accepts, 2u);
}

namespace {
// A converted connect, as a task: refused throws, canceled is a value, else a stream.
vtr::task<outcome<testing::failing_stream>> converted_connect(error code) {
  if (code == error::connection_refused)
    vtr::raise<vtr::connection_failure>(code);
  if (code != error{})
    co_return std::unexpected(code);
  co_return testing::failing_stream{error::timed_out};
}
vtr::task<void> legacy_connect_into(error code,
                                    result<legacy_stream<testing::failing_stream>>* out) {
  *out = co_await legacy_connect(converted_connect(code));
}
// A dns::stream_source shape over the converted connect.
struct converted_source {
  using stream_type = testing::failing_stream;
  using endpoint_type = ipv4_endpoint;
  error code{};
  vtr::task<outcome<testing::failing_stream>> connect(ipv4_endpoint, cancel_token) {
    return converted_connect(code);
  }
};
vtr::task<void> source_into(legacy_stream_source<converted_source>& src,
                            result<legacy_stream<testing::failing_stream>>* out) {
  *out = co_await src.connect({}, {});
}
} // namespace

TEST_CASE("async-io: a legacy connect and stream source return a refused connect as its code") {
  result<legacy_stream<testing::failing_stream>> got{std::unexpected(error::io_failure)};
  vtr::start_detached(legacy_connect_into(error::connection_refused, &got));
  CHECK(!got && got.error() == error::connection_refused);
  vtr::start_detached(legacy_connect_into(error::canceled, &got));
  CHECK(!got && got.error() == error::canceled);
  vtr::start_detached(legacy_connect_into(error{}, &got));
  REQUIRE(got.has_value());
  CHECK(got->err == error::timed_out); // the converted stream, in the old form
  CHECK(!got->shutdown_write().has_value());
  legacy_stream_source<converted_source> src{converted_source{error::connection_refused}};
  vtr::start_detached(source_into(src, &got));
  CHECK(!got && got.error() == error::connection_refused);
}

namespace {
testing::failing_listener open_listener(error code) {
  if (code != error{})
    vtr::raise<vtr::state_conflict>(code);
  return {};
}
} // namespace

TEST_CASE("async-io: legacy_open returns the opened object in the old form, or the code it "
          "threw") {
  auto opened = legacy_open([] { return open_listener(error{}); });
  static_assert(std::same_as<decltype(opened), result<legacy_listener<testing::failing_listener>>>);
  CHECK(opened.has_value());
  auto refused = legacy_open([] { return open_listener(error::address_in_use); });
  CHECK(!refused && refused.error() == error::address_in_use);
}

namespace {
using legacy_failing_socket = legacy_datagram_socket<testing::failing_datagram_socket>;
static_assert(datagram_socket<legacy_failing_socket>);

// What a datagram operation did: its value, or the code it threw.
struct seen_datagram {
  completion<std::size_t> sent{std::unexpected(error::io_failure), {}};
  completion<datagram_info<>> received{std::unexpected(error::io_failure), {}};
  bool threw = false;
  error code{};
};
template <class Socket>
vtr::task<void> exchange_into(Socket& s, vtr::fixed_buffer_pool<64, 2>& pool, seen_datagram* out) {
  try {
    out->received = co_await s.receive_from(pool.try_acquire());
    out->sent = co_await s.send_to(pool.try_acquire(), ipv4_endpoint{});
  } catch (const vtr::failure& f) {
    out->threw = true;
    out->code = f.code();
  }
}

testing::failing_datagram_socket bind_socket(error code) {
  if (code != error{})
    vtr::raise<vtr::state_conflict>(code);
  return {};
}

// A socket source whose sockets fail to bind with `err` (none when it is zero).
struct converted_socket_source {
  using socket_type = testing::failing_datagram_socket;
  error err{};
  socket_type open() { return bind_socket(err); }
};
} // namespace

TEST_CASE("async-io: a failing datagram socket throws io_failure and keeps an ICMP-derived code "
          "a value") {
  vtr::fixed_buffer_pool<64, 2> pool;
  testing::failing_datagram_socket s;
  seen_datagram broken;
  vtr::start_detached(exchange_into(s, pool, &broken));
  CHECK(broken.threw);
  CHECK(broken.code == error::io_failure);
  CHECK_EQ(pool.available(), 2u); // the lease went back while the failure was thrown
  s.err = error::connection_refused;
  seen_datagram refused;
  vtr::start_detached(exchange_into(s, pool, &refused));
  CHECK(!refused.threw);
  CHECK(!refused.received.status && refused.received.status.error() == error::connection_refused);
  CHECK(!refused.received.buffer.empty());
  CHECK(!refused.sent.status && refused.sent.status.error() == error::connection_refused);
  CHECK_EQ(s.receives, 2u);
  CHECK_EQ(s.sends, 1u);
}

TEST_CASE("async-io: a legacy datagram socket returns a thrown failure as its code with an "
          "empty lease, and values as they are") {
  vtr::fixed_buffer_pool<64, 2> pool;
  legacy_failing_socket s{testing::failing_datagram_socket{}};
  seen_datagram broken;
  vtr::start_detached(exchange_into(s, pool, &broken));
  CHECK(!broken.threw);
  CHECK(!broken.received.status && broken.received.status.error() == error::io_failure);
  CHECK(broken.received.buffer.empty());
  CHECK(!broken.sent.status && broken.sent.status.error() == error::io_failure);
  CHECK(broken.sent.buffer.empty());
  s.converted().err = error::host_unreachable; // the converted socket's own control
  seen_datagram unreachable;
  vtr::start_detached(exchange_into(s, pool, &unreachable));
  CHECK(!unreachable.threw);
  CHECK(!unreachable.received.status &&
        unreachable.received.status.error() == error::host_unreachable);
  CHECK(!unreachable.received.buffer.empty());
}

namespace {
// mdns's responder's shape: set_ttl from a noexcept function.
error ttl_from_noexcept(legacy_failing_socket& s) noexcept {
  auto set = s.set_ttl(255);
  return set ? error{} : set.error();
}
} // namespace

TEST_CASE("async-io: a legacy datagram socket's refused set_ttl is its code, so a noexcept "
          "caller does not terminate") {
  legacy_failing_socket s{testing::failing_datagram_socket{}};
  error (*volatile call)(legacy_failing_socket&) noexcept = &ttl_from_noexcept;
  CHECK(call(s) == error::io_failure);
  s.converted().err = error::closed;
  CHECK(call(s) == error::closed);
}

TEST_CASE("async-io: a datagram socket's bind and a socket source in the old form return the "
          "code bind threw") {
  auto bound = legacy_open([] { return bind_socket(error{}); });
  static_assert(std::same_as<decltype(bound), result<legacy_failing_socket>>);
  CHECK(bound.has_value());
  auto taken = legacy_open([] { return bind_socket(error::address_in_use); });
  CHECK(!taken && taken.error() == error::address_in_use);
  legacy_socket_source<converted_socket_source> src{converted_socket_source{}};
  static_assert(std::same_as<decltype(src.open()), result<legacy_failing_socket>>);
  CHECK(src.open().has_value());
  src.err = error::address_in_use;
  auto none = src.open();
  CHECK(!none && none.error() == error::address_in_use);
}

namespace {
// A timer service whose every sleep ends at once, counting them.
struct counting_timers {
  unsigned sleeps = 0;
  vtr::time::instant now() const noexcept { return {}; }
  struct sleep_awaiter {
    bool await_ready() noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) noexcept {}
    result<void> await_resume() noexcept { return {}; }
  };
  sleep_awaiter sleep_until(vtr::time::instant, cancel_token) {
    ++sleeps;
    return {};
  }
  struct deadline {
    deadline(counting_timers&, cancel_source&, vtr::time::instant) noexcept {}
  };
};
static_assert(timer_service<counting_timers>);

// A retry loop as `.claude/rules/errors.md` writes one: the failure is recorded in the
// handler, which ends before the loop suspends.
vtr::task<void> read_retrying(testing::failing_stream& s, counting_timers& t,
                              vtr::fixed_buffer_pool<64, 1>& pool, unsigned attempts,
                              unsigned* failures) {
  for (unsigned i = 0; i < attempts; ++i) {
    bool failed = false;
    try {
      (void)co_await s.read(pool.try_acquire());
    } catch (const vtr::io_failure&) {
      ++*failures;
      failed = true;
    }
    if (failed)
      co_await pause_until(t, t.now(), {});
  }
}
} // namespace

TEST_CASE("async-io: a failing stream throws io_failure on every read, and a catching retry "
          "loop suspends once per attempt") {
  vtr::fixed_buffer_pool<64, 1> pool;
  testing::failing_stream s;
  counting_timers t;
  unsigned failures = 0;
  vtr::start_detached(read_retrying(s, t, pool, 5, &failures));
  CHECK_EQ(s.reads, 5u);
  CHECK_EQ(failures, 5u);
  CHECK_EQ(t.sleeps, 5u);
  CHECK_EQ(pool.available(), 1u);
}

namespace {
using legacy_failing_block = legacy_block_device<testing::failing_block_device>;
static_assert(block_device<legacy_failing_block>);

vtr::task<void> block_read_into(legacy_failing_block& d, vtr::lease buffer,
                                completion<std::size_t>* out) {
  *out = co_await d.read_blocks(0, 1, std::move(buffer));
}
vtr::task<void> block_write_into(legacy_failing_block& d, vtr::lease buffer,
                                 completion<std::size_t>* out) {
  *out = co_await d.write_blocks(0, std::move(buffer));
}
vtr::task<void> block_flush_into(legacy_failing_block& d, outcome<void>* out) {
  *out = co_await d.flush();
}
// What the converted device did: the kind and code it threw ("none": nothing).
vtr::task<void> converted_block_read(testing::failing_block_device& d, vtr::lease buffer,
                                     seen* out) {
  try {
    out->c = co_await d.read_blocks(0, 1, std::move(buffer));
  } catch (const vtr::io_failure& f) {
    out->kind = "io_failure";
    out->code = f.code();
  } catch (const vtr::state_conflict& f) {
    out->kind = "state_conflict";
    out->code = f.code();
  }
}
} // namespace

TEST_CASE("async-io: a failing block device throws io_failure with its code, the lease "
          "released, and keeps canceled a value") {
  vtr::fixed_buffer_pool<1024, 1> pool;
  testing::failing_block_device d{.err = error::timed_out};
  seen s;
  vtr::start_detached(converted_block_read(d, pool.try_acquire(), &s));
  CHECK_EQ(std::string_view(s.kind), std::string_view("io_failure"));
  CHECK(s.code == error::timed_out);
  CHECK_EQ(pool.available(), 1u);
  d.err = error::closed;
  vtr::start_detached(converted_block_read(d, pool.try_acquire(), &s));
  CHECK_EQ(std::string_view(s.kind), std::string_view("state_conflict"));
  d.err = error::canceled;
  seen v;
  vtr::start_detached(converted_block_read(d, pool.try_acquire(), &v));
  CHECK_EQ(std::string_view(v.kind), std::string_view("none"));
  CHECK(!v.c.status && v.c.status.error() == error::canceled && !v.c.buffer.empty());
}

TEST_CASE("async-io: a legacy block device returns a thrown failure as its code, a borrowed "
          "lease back as it went in and a pooled one empty") {
  legacy_failing_block disk;
  alignas(8) std::byte storage[1024];
  vtr::lease borrowed = vtr::lease::borrow(storage);
  borrowed.set_region(16, 512);
  completion<std::size_t> c{std::unexpected(error::canceled), {}};
  vtr::start_detached(block_write_into(disk, std::move(borrowed), &c));
  CHECK(!c.status && c.status.error() == error::io_failure);
  CHECK(c.buffer.storage() == storage);
  CHECK_EQ(c.buffer.capacity(), 1024u);
  CHECK_EQ(c.buffer.offset(), 16u);
  CHECK_EQ(c.buffer.size(), 512u);
  CHECK_EQ(disk.writes, 1u);

  disk.err = error::read_only; // state_conflict, still a code here
  vtr::start_detached(block_read_into(disk, vtr::lease::borrow(storage), &c));
  CHECK(!c.status && c.status.error() == error::read_only);
  CHECK(c.buffer.storage() == storage);

  vtr::fixed_buffer_pool<1024, 1> pool;
  disk.err = error::io_failure;
  vtr::start_detached(block_read_into(disk, pool.try_acquire(), &c));
  CHECK(!c.status && c.status.error() == error::io_failure);
  CHECK(c.buffer.empty());
  CHECK_EQ(pool.available(), 1u);

  disk.err = error::canceled; // a value: the device's own lease, as it came back
  vtr::start_detached(block_read_into(disk, pool.try_acquire(), &c));
  CHECK(!c.status && c.status.error() == error::canceled);
  CHECK(!c.buffer.empty());
  c.buffer.reset();

  outcome<void> f;
  disk.err = error::not_connected;
  vtr::start_detached(block_flush_into(disk, &f));
  CHECK(!f && f.error() == error::not_connected);
  CHECK_EQ(disk.flushes, 1u);
}

namespace {
// The block suite's own checks, on a converted device that fails every request with
// `dev.err`; fail_device() sets it to `fault`. Every request completes inline.
struct failing_block_fixture {
  using device_type = testing::failing_block_device;
  static constexpr bool throws_failures = true;
  testing::failing_block_device dev;
  vtr::fixed_buffer_pool<1024, 4> pool;
  error fault = error::io_failure;
  device_type& device() { return dev; }
  vtr::lease buffer() { return pool.try_acquire(); }
  std::size_t buffers_free() { return pool.available(); }
  void fail_device() { dev.err = fault; }
  bool run(vtr::task<void> body) {
    struct hook_t : vtr::detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](vtr::detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    vtr::start_detached(std::move(body), &hook);
    return hook.done;
  }
};
} // namespace

TEST_CASE("async-io: the block suite fails a case whose device throws where it expected a "
          "value, and does not panic") {
  failing_block_fixture fixture;
  const auto result = testing::run_block_case(fixture, "write_read");
  REQUIRE(!result.ok());
  CHECK_EQ(std::string_view(result.expr),
           std::string_view("an operation threw a vtr::failure the case did not expect"));
  CHECK_EQ(fixture.pool.available(), 4u);
}

TEST_CASE("async-io: the block suite's failed device must throw io_failure, the leases back") {
  failing_block_fixture thrown_io;
  CHECK(testing::run_block_case(thrown_io, "failed_device_throws").ok());
  CHECK_EQ(thrown_io.dev.reads, 1u);
  CHECK_EQ(thrown_io.dev.writes, 1u);
  failing_block_fixture thrown_closed; // state_conflict: not what a failed device throws
  thrown_closed.fault = error::closed;
  CHECK(!testing::run_block_case(thrown_closed, "failed_device_throws").ok());
  failing_block_fixture refused; // invalid_argument from the write too
  refused.fault = error::invalid_argument;
  CHECK(!testing::run_block_case(refused, "failed_device_throws").ok());
}

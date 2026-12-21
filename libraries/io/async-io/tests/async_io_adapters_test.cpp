// stream_adapters.hpp over scripted implementations of their source concepts:
// byte_stream_as_stream over testing/scripted_stream.hpp (a byte_stream), and
// stream_as_byte_stream over the test-driven queue stream (queue_stream.hpp). The contract
// suites run through both in the simulator's exchange test.
#include "queue_stream.hpp"

#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/stream_adapters.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <cstring>
#include <string>
#include <string_view>

using namespace vtr::io;
using vtr::io::test::bytes_of;
using vtr::io::test::chars_of;
using vtr::io::test::queue_state;
using vtr::io::test::queue_stream;

namespace {

using scripted = testing::scripted_stream<false, 1024>;
using as_stream = byte_stream_as_stream<scripted, vtr::buffer_pool>;
static_assert(stream<as_stream> && abortable<as_stream>);
using as_bytes = stream_as_byte_stream<queue_stream>;
static_assert(byte_stream<as_bytes>);

// What an awaited operation ended with.
struct ended {
  bool done = false;
  error value{};
  error thrown{};
  std::string bytes;
  bool end = false;
};

vtr::task<void> write_of(as_stream& s, std::string_view chars, cancel_token token, ended& out) {
  try {
    outcome<void> done = co_await s.write(bytes_of(chars), write_option::none, token);
    if (!done)
      out.value = done.error();
  } catch (const vtr::failure& e) {
    out.thrown = e.code();
  }
  out.done = true;
}

vtr::task<void> read_of(as_stream& s, cancel_token token, ended& out) {
  try {
    outcome<vtr::lease> got = co_await s.read(token);
    if (!got)
      out.value = got.error();
    else if (got->empty())
      out.end = true;
    else
      out.bytes = std::string(chars_of(got->bytes()));
  } catch (const vtr::failure& e) {
    out.thrown = e.code();
  }
  out.done = true;
}

} // namespace

TEST_CASE("async-io byte_stream_as_stream: writes go to the byte stream one at a time, in "
          "order, each whole") {
  vtr::fixed_buffer_pool<64, 4> pool;
  as_stream s(scripted{}, pool);
  ended first, second;
  vtr::start_detached(write_of(s, "first;", {}, first));
  vtr::start_detached(write_of(s, "second", {}, second));
  CHECK_EQ(s.inner().pending_writes(), 1u); // the second waits behind the first
  CHECK_EQ(s.inner().pending_bytes(), std::string_view("first;"));
  s.inner().complete_write(2); // a short write: the rest is sent next
  s.inner().poll();
  CHECK(!first.done);
  CHECK_EQ(s.inner().pending_bytes(), std::string_view("rst;"));
  s.inner().complete_write();
  s.inner().poll();
  CHECK(first.done && first.thrown == error{});
  CHECK_EQ(s.inner().pending_bytes(), std::string_view("second"));
  s.inner().complete_write();
  s.inner().poll();
  CHECK(second.done && second.thrown == error{});
  CHECK_EQ(s.inner().wire(), std::string_view("first;second"));
}

TEST_CASE("async-io byte_stream_as_stream: a write failed partway breaks the output") {
  vtr::fixed_buffer_pool<64, 4> pool;
  as_stream s(scripted{}, pool);
  ended cut, behind, later;
  vtr::start_detached(write_of(s, "cut write", {}, cut));
  vtr::start_detached(write_of(s, "behind", {}, behind));
  s.inner().complete_write(3);
  s.inner().poll();
  s.inner().fail_write(error::connection_reset);
  s.inner().poll();
  CHECK(cut.thrown == error::connection_reset);
  CHECK(behind.thrown == error::connection_aborted); // never joined to a cut write
  vtr::start_detached(write_of(s, "later", {}, later));
  CHECK(later.thrown == error::connection_aborted);
  CHECK_EQ(s.inner().wire(), std::string_view("cut"));
}

TEST_CASE("async-io byte_stream_as_stream: a write that failed whole leaves the output usable") {
  vtr::fixed_buffer_pool<64, 4> pool;
  as_stream s(scripted{}, pool);
  ended failed, after;
  vtr::start_detached(write_of(s, "lost", {}, failed));
  s.inner().fail_write(error::timed_out);
  s.inner().poll();
  CHECK(failed.thrown == error::timed_out);
  vtr::start_detached(write_of(s, "after", {}, after));
  s.inner().complete_write();
  s.inner().poll();
  CHECK(after.done && after.thrown == error{});
}

TEST_CASE("async-io byte_stream_as_stream: a byte stream write that takes nothing is an "
          "io_failure") {
  vtr::fixed_buffer_pool<64, 4> pool;
  as_stream s(scripted{}, pool);
  ended stuck;
  vtr::start_detached(write_of(s, "stuck", {}, stuck));
  s.inner().complete_write(0);
  s.inner().poll();
  CHECK(stuck.done && stuck.thrown == error::io_failure); // not a retry without end
}

TEST_CASE("async-io byte_stream_as_stream: a write canceled before its turn sends nothing") {
  vtr::fixed_buffer_pool<64, 4> pool;
  as_stream s(scripted{}, pool);
  cancel_source source;
  ended first, dropped;
  vtr::start_detached(write_of(s, "first", {}, first));
  vtr::start_detached(write_of(s, "dropped", source.token(), dropped));
  source.request_cancel();
  s.inner().complete_write();
  s.inner().poll();
  CHECK(dropped.done && dropped.value == error::canceled);
  CHECK_EQ(s.inner().wire(), std::string_view("first"));
}

TEST_CASE("async-io byte_stream_as_stream: a read takes a source buffer; the end is an empty "
          "lease and its buffer goes back") {
  vtr::fixed_buffer_pool<64, 4> pool;
  as_stream s(scripted{}, pool);
  ended data, end;
  vtr::start_detached(read_of(s, {}, data));
  CHECK_EQ(pool.available(), 3u);
  s.inner().feed("data");
  s.inner().poll();
  CHECK_EQ(data.bytes, std::string("data"));
  vtr::start_detached(read_of(s, {}, end));
  s.inner().feed_eof();
  s.inner().poll();
  CHECK(end.done && end.end);
  CHECK_EQ(pool.available(), 4u);
}

TEST_CASE("async-io byte_stream_as_stream: an empty source is no_buffer_space, a value") {
  vtr::fixed_buffer_pool<64, 1> pool;
  as_stream s(scripted{}, pool);
  vtr::lease held = pool.try_acquire();
  ended starved, later;
  vtr::start_detached(read_of(s, {}, starved));
  CHECK(starved.done && starved.value == error::no_buffer_space);
  held.reset();
  vtr::start_detached(read_of(s, {}, later)); // the read flag was cleared
  s.inner().feed("x");
  s.inner().poll();
  CHECK_EQ(later.bytes, std::string("x"));
}

TEST_CASE("async-io byte_stream_as_stream: a canceled read loses nothing") {
  vtr::fixed_buffer_pool<64, 4> pool;
  as_stream s(scripted{}, pool);
  cancel_source source;
  ended canceled, next;
  vtr::start_detached(read_of(s, source.token(), canceled));
  source.request_cancel();
  s.inner().poll();
  CHECK(canceled.done && canceled.value == error::canceled);
  s.inner().feed("kept");
  vtr::start_detached(read_of(s, {}, next));
  s.inner().poll();
  CHECK_EQ(next.bytes, std::string("kept"));
  CHECK_EQ(pool.available(), 4u);
}

namespace {
vtr::task<void> read_once(as_stream& s) { (void)co_await s.read(); }
} // namespace

TEST_CASE("async-io byte_stream_as_stream: an abandoned write or read and a second read "
          "panic") {
  CHECK(vtr::testing::panics([] {
    vtr::fixed_buffer_pool<64, 4> pool;
    as_stream s(scripted{}, pool);
    auto dropped = s.read(); // reserves a reader before await_suspend
    CHECK(!dropped.await_ready());
  }));
  CHECK(vtr::testing::panics([] {
    vtr::fixed_buffer_pool<64, 4> pool;
    as_stream s(scripted{}, pool);
    {
      auto dropped = s.write(bytes_of("x")); // queued at its destruction
    }
  }));
  CHECK(vtr::testing::panics([] {
    vtr::fixed_buffer_pool<64, 4> pool;
    as_stream s(scripted{}, pool);
    vtr::task<void> reading = read_once(s);
    reading.handle().resume(); // suspends in the read
  }));
  CHECK(vtr::testing::panics([] {
    vtr::fixed_buffer_pool<64, 4> pool;
    as_stream s(scripted{}, pool);
    cancel_source source;
    source.request_cancel();
    auto first = s.read(source.token());
    auto second = s.read(source.token());
  }));
}

TEST_CASE("async-io byte_stream_as_stream: completed unawaited reads release the reader slot") {
  vtr::fixed_buffer_pool<64, 1> pool;
  as_stream s(scripted{}, pool);
  cancel_source source;
  source.request_cancel();
  {
    auto completed = s.read(source.token());
    CHECK(completed.await_ready());
  }
  CHECK_EQ(pool.available(), 1u);
  vtr::lease held = pool.try_acquire();
  {
    auto starved = s.read();
    CHECK(starved.await_ready());
  }
  held.reset();
  ended next;
  vtr::start_detached(read_of(s, {}, next));
  s.inner().feed("reused");
  s.inner().poll();
  CHECK_EQ(next.bytes, std::string("reused"));
  CHECK_EQ(pool.available(), 1u);
}

// --- stream_as_byte_stream ----------------------------------------------------------------

namespace {

struct read_seen {
  std::string first, second;
  std::size_t first_status = 0;
  error early{};
  error closed{};
  std::uint32_t available_after_throw = 0;
};

vtr::task<void> reads(as_bytes& s, vtr::buffer_pool& pool, read_seen& out) {
  vtr::lease small = pool.try_acquire(60); // 4 bytes of room
  completion<std::size_t> one = co_await s.read(std::move(small));
  out.first_status = *one.status;
  out.first = std::string(chars_of(one.buffer.bytes()));
  one.buffer.reset();
  completion<std::size_t> two = co_await s.read(pool.try_acquire());
  out.second = std::string(chars_of(two.buffer.bytes()));
  two.buffer.reset();
  vtr::lease full = pool.try_acquire(64); // no room at all
  try {
    (void)co_await s.read(std::move(full));
  } catch (const vtr::invalid_argument& e) {
    out.early = e.code();
  }
  out.available_after_throw = pool.available();
  s.close();
  try {
    (void)co_await s.read(pool.try_acquire());
  } catch (const vtr::state_conflict& e) {
    out.closed = e.code();
  }
}

} // namespace

TEST_CASE("async-io stream_as_byte_stream: a read keeps what does not fit for the next read") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  as_bytes s{queue_stream(state)};
  state.feed("abcdef");
  read_seen seen;
  vtr::start_detached(reads(s, pool, seen));
  CHECK_EQ(seen.first_status, 4u);
  CHECK_EQ(seen.first, std::string("abcd"));
  CHECK_EQ(seen.second, std::string("ef"));
  CHECK_EQ(state.reads_issued, 1); // the second read was served from what was kept
  CHECK(seen.early == error::invalid_argument);
  CHECK_EQ(seen.available_after_throw, 8u); // the caller's lease went back
  CHECK(seen.closed == error::closed);
  CHECK_EQ(pool.available(), 8u);
}

namespace {
vtr::task<void> write_lease(as_bytes& s, vtr::lease buffer, std::size_t& out) {
  completion<std::size_t> done = co_await s.write(std::move(buffer));
  out = *done.status;
}
} // namespace

TEST_CASE("async-io stream_as_byte_stream: a write lends the lease until the stream's write "
          "completes") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  as_bytes s{queue_stream(state)};
  vtr::lease buffer = pool.try_acquire();
  std::memcpy(buffer.append(5).data(), "hello", 5);
  std::size_t written = 0;
  vtr::start_detached(write_lease(s, std::move(buffer), written));
  CHECK_EQ(state.front_bytes(), std::string_view("hello"));
  CHECK_EQ(pool.available(), 7u); // lent, not copied
  state.complete_write();
  state.poll();
  CHECK_EQ(written, 5u);
  CHECK_EQ(pool.available(), 8u);
}

TEST_CASE("async-io stream_as_byte_stream: shutdown_write issues one empty shutdown write") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  as_bytes s{queue_stream(state)};
  s.shutdown_write();
  s.shutdown_write();
  CHECK_EQ(state.writes_issued, 1);
  CHECK(state.writes.front().bytes().empty());
  CHECK(state.writes.front().option() == write_option::flush_and_shutdown_write);
  s.close(); // ends it; the adapter drops it without a panic
  CHECK(state.writes.empty());
  state.poll();
  bool refused = false;
  try {
    s.shutdown_write();
  } catch (const vtr::state_conflict& e) {
    refused = e.code() == error::closed;
  }
  CHECK(refused);
}

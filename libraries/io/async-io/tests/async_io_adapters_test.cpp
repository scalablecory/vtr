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
#include <limits>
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

vtr::task<void> write_of(as_stream& s, std::string_view chars, cancel_token token, ended& out,
                         write_option option = write_option::none) {
  try {
    outcome<void> done = co_await s.write(bytes_of(chars), option, token);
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

TEST_CASE("async-io borrowed write cursor: chunks preserve logical progress and final option") {
  detail::borrowed_write_cursor cursor{
      .remaining = 8, .limit = 3, .option = write_option::flush_and_shutdown_write};
  CHECK_EQ(cursor.size(), 3U);
  CHECK(cursor.next_option() == write_option::none);
  cursor.advance(2);
  CHECK_EQ(cursor.sent, 2U);
  CHECK_EQ(cursor.size(), 3U);
  CHECK(cursor.next_option() == write_option::none);
  cursor.advance(3);
  CHECK_EQ(cursor.sent, 5U);
  CHECK_EQ(cursor.size(), 3U);
  CHECK(cursor.next_option() == write_option::flush_and_shutdown_write);
  cursor.advance(1);
  CHECK_EQ(cursor.size(), 2U);
  CHECK(cursor.next_option() == write_option::flush_and_shutdown_write);
  cursor.advance(2);
  CHECK_EQ(cursor.sent, 8U);
  CHECK_EQ(cursor.remaining, 0U);
}

TEST_CASE("async-io borrowed write cursor: lease width never truncates the logical span") {
  for (std::size_t n :
       {std::size_t{0}, std::size_t{1}, std::size_t{4294967294ULL}, std::size_t{4294967295ULL}}) {
    detail::borrowed_write_cursor cursor{.remaining = n, .option = write_option::flush};
    CHECK_EQ(cursor.size(), n);
    CHECK(cursor.next_option() == write_option::flush);
  }
  if constexpr (sizeof(std::size_t) > 4) {
    detail::borrowed_write_cursor cursor{.remaining = static_cast<std::size_t>(4294967296ULL),
                                         .option = write_option::flush_and_shutdown_write};
    CHECK_EQ(cursor.size(), 4294967295U);
    CHECK(cursor.next_option() == write_option::none);
    cursor.advance(4294967295U);
    CHECK_EQ(cursor.size(), 1U);
    CHECK(cursor.next_option() == write_option::flush_and_shutdown_write);
    detail::borrowed_write_cursor largest{.remaining = std::numeric_limits<std::size_t>::max(),
                                          .option = write_option::flush};
    CHECK_EQ(largest.size(), 4294967295U);
    CHECK(largest.next_option() == write_option::none);
    largest.advance(4294967295U);
    CHECK_EQ(largest.sent, std::size_t{4294967295U});
    CHECK_EQ(largest.remaining, std::numeric_limits<std::size_t>::max() - 4294967295U);
    CHECK(largest.next_option() == write_option::none);
  }
}

TEST_CASE("async-io byte_stream_as_stream: partial final write retains shutdown until complete") {
  vtr::fixed_buffer_pool<64, 4> pool;
  as_stream s(scripted{}, pool);
  ended done;
  vtr::start_detached(write_of(s, "final", {}, done, write_option::flush_and_shutdown_write));
  CHECK(s.inner().pending_option() == write_option::flush_and_shutdown_write);
  s.inner().complete_write(2);
  s.inner().poll();
  CHECK(!done.done);
  CHECK_EQ(s.inner().pending_bytes(), std::string_view("nal"));
  CHECK(s.inner().pending_option() == write_option::flush_and_shutdown_write);
  s.inner().complete_write();
  s.inner().poll();
  CHECK(done.done && done.thrown == error{});
  CHECK_EQ(s.inner().wire(), std::string_view("final"));
}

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
    auto first = s.read();
    auto second = s.read();
    vtr::testing::exit_child(1); // a missing reader guard must not reach cleanup guards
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

namespace {
// A native close requests completion; the test delivers the terminal event later.
class delayed_close_stream : public queue_stream {
public:
  delayed_close_stream(queue_state& state, int& handles) noexcept
      : queue_stream(state), state_(&state), handles_(&handles) {
    ++*handles_;
  }
  delayed_close_stream(delayed_close_stream&& other) noexcept
      : queue_stream(static_cast<queue_stream&>(other)), state_(other.state_),
        handles_(std::exchange(other.handles_, nullptr)) {}
  ~delayed_close_stream() {
    if (handles_)
      --*handles_;
  }
  void close() noexcept { state_->closed = true; }
  void abort() noexcept { close(); }

private:
  queue_state* state_;
  int* handles_;
};

// Same handle accounting with terminal completion delivered by close itself.
class terminal_close_stream : public delayed_close_stream {
public:
  using delayed_close_stream::delayed_close_stream;
  void close() noexcept { queue_stream::close(); }
};

// Completes inside issue, before any continuation can have been installed.
struct immediate_write_ops {
  using stream_type = queue_state;
  static void issue(queue_state& state, lent_write& op) {
    ++state.writes_issued;
    (void)op.end(error{});
  }
  static void cancel(queue_state&, lent_write&) noexcept {}
};
struct native_marker {
  int value;
};
// A provider that either completes synchronously or throws during native issue.
template <int Mode>
class immediate_shutdown_stream : public queue_stream {
public:
  explicit immediate_shutdown_stream(queue_state& state) : queue_stream(state), state_(&state) {}
  write_awaiter<immediate_write_ops> write(std::span<const std::byte> bytes,
                                           write_option option = write_option::none,
                                           cancel_token token = {}) {
    if constexpr (Mode == 1)
      throw native_marker{73};
    if constexpr (Mode == 2)
      throw std::bad_alloc{};
    return {*state_, bytes, option, token};
  }

private:
  queue_state* state_;
};
} // namespace

TEST_CASE(
    "async-io stream_as_byte_stream: shutdown retains the native handle until terminal close") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  int handles = 0;
  {
    stream_as_byte_stream<delayed_close_stream> s{delayed_close_stream(state, handles)};
    s.shutdown_write();
    s.close();
    CHECK_EQ(handles, 1);
    CHECK(!state.writes.empty());
  }
  CHECK_EQ(handles, 1);
  state.complete_write(error::closed);
  CHECK_EQ(handles, 1); // completed but its coroutine has not consumed the result
  state.poll();
  CHECK_EQ(handles, 0);
  CHECK(state.writes.empty());
}

TEST_CASE(
    "async-io stream_as_byte_stream: shutdown error is observed once with read bytes retained") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  as_bytes s{queue_stream(state)};
  auto read = s.read(pool.try_acquire());
  CHECK(!read.await_ready());
  s.shutdown_write();
  state.complete_write(error::connection_reset);
  state.poll();
  state.feed("retained");
  CHECK(read.await_ready());
  bool failed = false;
  try {
    (void)read.await_resume();
  } catch (const vtr::connection_failure& failure) {
    failed = failure.code() == error::connection_reset;
  }
  CHECK(failed);
  auto next = s.read(pool.try_acquire());
  REQUIRE(next.await_ready());
  auto done = next.await_resume();
  REQUIRE(done.status);
  CHECK_EQ(chars_of(done.buffer.bytes()), std::string_view("retained"));
  CHECK_EQ(state.reads_issued, 1);
  s.shutdown_write(); // observed exception was consumed, no second shutdown issued
  CHECK_EQ(state.writes_issued, 1);
}

TEST_CASE("async-io stream_as_byte_stream: issued native awaiters outlive adapter destruction") {
  CHECK(vtr::testing::holds_in_child([] {
    vtr::fixed_buffer_pool<64, 8> pool;
    queue_state state(pool);
    int handles = 0;
    {
      using adapted = stream_as_byte_stream<terminal_close_stream>;
      auto* s = new adapted{terminal_close_stream(state, handles)};
      auto read = s->read(pool.try_acquire());
      {
        auto write = s->write(pool.try_acquire());
        delete s;
        if (handles != 1)
          vtr::testing::exit_child(1); // check actual S before later operations or cleanup
        bool read_closed = false, write_closed = false;
        try {
          (void)read.await_resume();
        } catch (const vtr::state_conflict& failure) {
          read_closed = failure.code() == error::closed;
        }
        try {
          (void)write.await_resume();
        } catch (const vtr::state_conflict& failure) {
          write_closed = failure.code() == error::closed;
        }
        if (!read_closed || !write_closed || handles != 1)
          vtr::testing::exit_child(1);
      }
      if (handles != 1)
        vtr::testing::exit_child(1); // read awaiter still owns the native handle
    }
    return handles == 0 && pool.available() == 8u;
  }));
}

TEST_CASE(
    "async-io stream_as_byte_stream: known shutdown failure belongs to one issued operation") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  as_bytes s{queue_stream(state)};
  s.shutdown_write();
  state.complete_write(error::connection_reset);
  state.poll();
  auto failed = s.read(pool.try_acquire());
  CHECK(failed.await_ready());
  CHECK_EQ(state.reads_issued, 0);
  auto next = s.read(pool.try_acquire());
  CHECK(!next.await_ready());
  state.feed("next");
  bool observed = false;
  try {
    (void)failed.await_resume();
  } catch (const vtr::connection_failure& failure) {
    observed = failure.code() == error::connection_reset;
  }
  CHECK(observed);
  auto done = next.await_resume();
  REQUIRE(done.status);
  CHECK_EQ(chars_of(done.buffer.bytes()), std::string_view("next"));
}

TEST_CASE("async-io stream_as_byte_stream: native failure precedes cached shutdown failure") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  as_bytes s{queue_stream(state)};
  auto read = s.read(pool.try_acquire());
  s.shutdown_write();
  state.complete_write(error::connection_reset);
  state.poll();
  state.fail_reads(error::io_failure);
  bool native = false, shutdown = false;
  try {
    (void)read.await_resume();
  } catch (const vtr::io_failure& failure) {
    native = failure.code() == error::io_failure;
  }
  try {
    s.shutdown_write();
  } catch (const vtr::connection_failure& failure) {
    shutdown = failure.code() == error::connection_reset;
  }
  CHECK(native);
  CHECK(shutdown);
  s.shutdown_write();
}

TEST_CASE("async-io stream_as_byte_stream: moved shutdown survives queued send close and abort") {
  for (bool abort : {false, true}) {
    vtr::fixed_buffer_pool<64, 8> pool;
    queue_state state(pool);
    int handles = 0;
    {
      stream_as_byte_stream<delayed_close_stream> source{delayed_close_stream(state, handles)};
      auto buffer = pool.try_acquire();
      std::memcpy(buffer.append(4).data(), "send", 4);
      auto write = source.write(std::move(buffer));
      source.shutdown_write();
      stream_as_byte_stream<delayed_close_stream> moved{std::move(source)};
      if (abort)
        moved.abort();
      else
        moved.close();
      CHECK_EQ(state.front_bytes(), std::string_view("send"));
      CHECK_EQ(pool.available(), 7u);
      state.complete_write(error::closed);
      bool closed = false;
      try {
        (void)write.await_resume();
      } catch (const vtr::state_conflict& failure) {
        closed = failure.code() == error::closed;
      }
      CHECK(closed);
    }
    CHECK_EQ(handles, 1);
    state.complete_write(error::closed);
    state.poll();
    CHECK_EQ(handles, 0);
    CHECK_EQ(pool.available(), 8u);
  }
}

TEST_CASE("async-io stream_as_byte_stream: synchronous shutdown and native issue exceptions") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  {
    stream_as_byte_stream<immediate_shutdown_stream<0>> s{immediate_shutdown_stream<0>(state)};
    s.shutdown_write();
    s.shutdown_write();
    CHECK_EQ(state.writes_issued, 1);
    CHECK(state.ready.empty());
  }
  {
    stream_as_byte_stream<immediate_shutdown_stream<1>> s{immediate_shutdown_stream<1>(state)};
    s.shutdown_write();
    bool observed = false;
    try {
      s.shutdown_write();
    } catch (const native_marker& failure) {
      observed = failure.value == 73;
    }
    CHECK(observed);
    s.shutdown_write();
  }
  {
    stream_as_byte_stream<immediate_shutdown_stream<2>> s{immediate_shutdown_stream<2>(state)};
    s.shutdown_write();
    auto failed = s.write(pool.try_acquire());
    CHECK(failed.await_ready());
    bool observed = false;
    try {
      (void)failed.await_resume();
    } catch (const std::bad_alloc&) {
      observed = true;
    }
    CHECK(observed);
    s.shutdown_write();
  }
}

TEST_CASE("async-io stream_as_byte_stream: move assignment retains both pending shutdowns") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state first(pool), second(pool);
  int handles = 0;
  {
    stream_as_byte_stream<delayed_close_stream> source{delayed_close_stream(first, handles)};
    stream_as_byte_stream<delayed_close_stream> target{delayed_close_stream(second, handles)};
    source.shutdown_write();
    target.shutdown_write();
    target = std::move(source);
    CHECK(second.closed);
    CHECK(!first.closed);
    CHECK_EQ(handles, 2);
  }
  CHECK(first.closed);
  CHECK_EQ(handles, 2);
  first.complete_write();
  first.poll();
  CHECK_EQ(handles, 1);
  second.complete_write(error::closed);
  second.poll();
  CHECK_EQ(handles, 0);
}

TEST_CASE("async-io stream_as_byte_stream: close preserves already-terminal native outcomes") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  as_bytes s{queue_stream(state)};
  auto read = s.read(pool.try_acquire());
  auto buffer = pool.try_acquire();
  std::memcpy(buffer.append(4).data(), "sent", 4);
  auto write = s.write(std::move(buffer));
  state.feed("read");
  state.complete_write();
  s.shutdown_write();
  s.close();
  state.poll(); // hidden shutdown consumes closed, both user operations were already terminal
  auto received = read.await_resume();
  auto sent = write.await_resume();
  REQUIRE(received.status);
  REQUIRE(sent.status);
  CHECK_EQ(chars_of(received.buffer.bytes()), std::string_view("read"));
  CHECK_EQ(*sent.status, 4u);
  auto after = s.write(pool.try_acquire());
  REQUIRE(after.await_ready());
  bool closed = false;
  try {
    (void)after.await_resume();
  } catch (const vtr::state_conflict& failure) {
    closed = failure.code() == error::closed;
  }
  CHECK(closed);
  CHECK_EQ(state.writes_issued, 2);
}

TEST_CASE("async-io stream_as_byte_stream: native EOF precedes cached shutdown failure") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  as_bytes s{queue_stream(state)};
  auto read = s.read(pool.try_acquire());
  s.shutdown_write();
  state.complete_write(error::connection_reset);
  state.poll();
  state.feed_end();
  auto eof = read.await_resume();
  REQUIRE(eof.status);
  CHECK_EQ(*eof.status, 0u);
  bool shutdown = false;
  try {
    s.shutdown_write();
  } catch (const vtr::connection_failure& failure) {
    shutdown = failure.code() == error::connection_reset;
  }
  CHECK(shutdown);
  s.shutdown_write();
}

TEST_CASE("async-io stream_as_byte_stream: postclose operations reject before cached failure") {
  vtr::fixed_buffer_pool<64, 8> pool;
  queue_state state(pool);
  as_bytes s{queue_stream(state)};
  s.shutdown_write();
  state.complete_write(error::connection_reset);
  state.poll();
  s.close();
  auto read = s.read(pool.try_acquire());
  auto write = s.write(pool.try_acquire());
  bool read_closed = false, write_closed = false;
  try {
    (void)read.await_resume();
  } catch (const vtr::state_conflict& failure) {
    read_closed = failure.code() == error::closed;
  }
  try {
    (void)write.await_resume();
  } catch (const vtr::state_conflict& failure) {
    write_closed = failure.code() == error::closed;
  }
  CHECK(read_closed);
  CHECK(write_closed);
  CHECK_EQ(state.reads_issued, 0);
  CHECK_EQ(state.writes_issued, 1);
}

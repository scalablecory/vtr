// The parts of decision 0054's stream an implementation and a parser build on, over the
// test-driven queue stream (queue_stream.hpp): the operation awaiters of stream_ops.hpp,
// io::send_ring and io::reader.
#include "queue_stream.hpp"

#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/reader.hpp>
#include <vtr/io/testing/send_ring.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

#include <string>
#include <string_view>

using namespace vtr::io;
using vtr::io::test::bytes_of;
using vtr::io::test::chars_of;
using vtr::io::test::queue_state;
using vtr::io::test::queue_stream;

namespace {

// What an awaited operation ended with: done, a value, or a thrown kind with its code.
struct ended {
  bool done = false;
  error value{};     // a value the operation completed with (canceled, ...)
  error thrown{};    // the code of a thrown connection_failure or state_conflict
  std::string bytes; // a read's bytes
  bool end = false;  // a read's empty lease
};

vtr::task<void> await_write(queue_stream& s, std::string_view chars, cancel_token token,
                            ended& out) {
  try {
    outcome<void> done = co_await s.write(bytes_of(chars), vtr::io::write, token);
    if (!done)
      out.value = done.error();
  } catch (const vtr::connection_failure& e) {
    out.thrown = e.code();
  } catch (const vtr::state_conflict& e) {
    out.thrown = e.code();
  }
  out.done = true;
}

vtr::task<void> await_read(queue_stream& s, cancel_token token, ended& out) {
  try {
    outcome<vtr::lease> got = co_await s.read(token);
    if (!got)
      out.value = got.error();
    else if (got->empty())
      out.end = true;
    else
      out.bytes = std::string(chars_of(got->bytes()));
  } catch (const vtr::connection_failure& e) {
    out.thrown = e.code();
  } catch (const vtr::state_conflict& e) {
    out.thrown = e.code();
  }
  out.done = true;
}

// Issues two writes before awaiting either, then awaits them newest first.
vtr::task<void> two_writes(queue_stream& s, int& order) {
  auto first = s.write(bytes_of("first;"));
  auto second = s.write(bytes_of("second"));
  (void)co_await second;
  order = first.await_ready() ? 2 : 1;
  (void)co_await first;
}

} // namespace

TEST_CASE("async-io stream ops: a write takes its place at the call, before it is awaited") {
  vtr::fixed_buffer_pool<64, 4> pool;
  queue_state state(pool);
  queue_stream s(state);
  int order = 0;
  vtr::start_detached(two_writes(s, order));
  CHECK_EQ(state.writes_issued, 2);
  CHECK_EQ(state.front_bytes(), std::string_view("first;"));
  state.complete_write();
  state.complete_write();
  CHECK_EQ(state.poll(), 1); // only the second was awaited; the first was ready at its await
  CHECK_EQ(order, 2);
  CHECK_EQ(state.wire, std::string("first;second"));
}

TEST_CASE("async-io stream ops: a failed write throws its kind; a canceled one is a value") {
  vtr::fixed_buffer_pool<64, 4> pool;
  queue_state state(pool);
  queue_stream s(state);
  ended failed, canceled;
  cancel_source source;
  vtr::start_detached(await_write(s, "reset", {}, failed));
  vtr::start_detached(await_write(s, "drop", source.token(), canceled));
  state.complete_write(error::connection_reset);
  source.request_cancel();
  CHECK(state.writes.empty()); // the cancel unlinked it
  CHECK(!canceled.done);       // and resumed nothing inside request_cancel()
  CHECK_EQ(state.poll(), 2);
  CHECK(failed.done && failed.thrown == error::connection_reset);
  CHECK(canceled.done && canceled.value == error::canceled && canceled.thrown == error{});
  CHECK(state.wire.empty());
}

TEST_CASE("async-io stream ops: a token canceled before the call cancels at once") {
  vtr::fixed_buffer_pool<64, 4> pool;
  queue_state state(pool);
  queue_stream s(state);
  cancel_source source;
  source.request_cancel();
  ended wrote, read;
  vtr::start_detached(await_write(s, "never", source.token(), wrote));
  vtr::start_detached(await_read(s, source.token(), read));
  state.poll();
  CHECK(wrote.done && wrote.value == error::canceled);
  CHECK(read.done && read.value == error::canceled);
  CHECK(state.writes.empty() && state.reader == nullptr);
}

TEST_CASE("async-io stream ops: a read takes a fed lease; a canceled read loses nothing") {
  vtr::fixed_buffer_pool<64, 4> pool;
  queue_state state(pool);
  queue_stream s(state);
  ended canceled, next, last;
  cancel_source source;
  vtr::start_detached(await_read(s, source.token(), canceled));
  source.request_cancel();
  CHECK(!canceled.done);
  state.poll();
  CHECK(canceled.done && canceled.value == error::canceled);
  state.feed("data");
  vtr::start_detached(await_read(s, {}, next));
  CHECK(next.done); // a queued lease completes the read at the call
  CHECK_EQ(next.bytes, std::string("data"));
  CHECK_EQ(pool.available(), 4u);
  vtr::start_detached(await_read(s, {}, last));
  state.feed_end();
  state.poll();
  CHECK(last.done && last.end);
}

TEST_CASE("async-io stream ops: close ends a pending read and the pending writes as closed") {
  vtr::fixed_buffer_pool<64, 4> pool;
  queue_state state(pool);
  queue_stream s(state);
  ended read, wrote;
  vtr::start_detached(await_read(s, {}, read));
  vtr::start_detached(await_write(s, "out", {}, wrote));
  s.close();
  CHECK(!read.done && !wrote.done);
  state.poll();
  CHECK(read.thrown == error::closed);
  CHECK(wrote.thrown == error::closed);
}

TEST_CASE("async-io stream ops: dropping successful unread data releases storage and reader") {
  vtr::fixed_buffer_pool<64, 1> pool;
  queue_state state(pool);
  queue_stream s(state);
  state.feed("discarded");
  CHECK_EQ(pool.available(), 0u);
  {
    auto completed = s.read();
    REQUIRE(completed.await_ready());
    CHECK(state.rx.empty());
    CHECK_EQ(pool.available(), 0u); // the completed operation owns the data
  }
  CHECK_EQ(pool.available(), 1u);
  CHECK_EQ(state.reader, nullptr);
  CHECK_EQ(state.poll(), 0); // dropping an unawaited result queued no continuation
  state.feed("replacement");
  ended next;
  vtr::start_detached(await_read(s, {}, next));
  CHECK(next.done);
  CHECK_EQ(next.bytes, std::string("replacement"));
  CHECK_EQ(state.reads_issued, 2);
  CHECK_EQ(pool.available(), 1u);
}

namespace {
vtr::task<void> await_one_write(queue_stream& s) { (void)co_await s.write(bytes_of("x")); }
} // namespace

TEST_CASE("async-io stream ops: an abandoned operation panics, ended or not") {
  CHECK(vtr::testing::panics([] {
    vtr::fixed_buffer_pool<64, 4> pool;
    queue_state state(pool);
    queue_stream s(state);
    // Pending at its destruction, never awaited (a read: a pending write is also still
    // linked into the stream's list, whose hook would panic on its own).
    auto dropped = s.read();
  }));
  CHECK(vtr::testing::panics([] {
    vtr::fixed_buffer_pool<64, 4> pool;
    queue_state state(pool);
    queue_stream s(state);
    vtr::task<void> waiting = await_one_write(s);
    waiting.handle().resume();
    state.complete_write(); // ended; its coroutine is not resumed yet
    // `waiting` is destroyed here, its write still outstanding.
  }));
  CHECK(!vtr::testing::panics([] {
    vtr::fixed_buffer_pool<64, 4> pool;
    queue_state state(pool);
    queue_stream s(state);
    auto finished = s.write(bytes_of("x"));
    state.complete_write(); // ended before it was awaited: nothing waits for it
  }));
}

// --- send_ring ----------------------------------------------------------------------------

TEST_CASE("async-io send ring: reservations wrap to the front once the head passes") {
  vtr::static_storage<64> memory;
  send_ring ring(memory.borrow());
  CHECK_EQ(ring.capacity(), 64u);
  CHECK(ring.reserve(0).empty());
  CHECK(ring.reserve(65).empty());
  auto room = ring.reserve(40);
  CHECK_EQ(room.data(), memory.bytes);
  const auto one = ring.commit(40);
  const auto two_room = ring.reserve(20);
  CHECK_EQ(two_room.data(), memory.bytes + 40);
  const auto two = ring.commit(20);
  CHECK_EQ(two.size(), 20u);
  CHECK(ring.reserve(30).empty()); // 4 at the end, none at the front
  ring.release(one.size());
  const auto wrapped = ring.reserve(30);
  CHECK_EQ(wrapped.data(), memory.bytes); // the 4 bytes at the end are skipped
  const auto three = ring.commit(30);
  CHECK_EQ(three.data(), memory.bytes);
  CHECK_EQ(ring.used(), 50u);
  CHECK(ring.reserve(20).empty()); // 10 free between tail and head
  CHECK_EQ(ring.reserve(10).data(), memory.bytes + 30);
  (void)ring.commit(0);     // nothing kept
  ring.release(two.size()); // the head passes the skipped end
  CHECK_EQ(ring.used(), 30u);
  CHECK_EQ(ring.reserve(34).data(), memory.bytes + 30);
  const auto part = ring.commit(4); // only 4 of the 34 kept
  CHECK_EQ(part.size(), 4u);
  CHECK_EQ(ring.used(), 34u);
  ring.release(34);
  CHECK_EQ(ring.used(), 0u);
  CHECK_EQ(ring.reserve(64).data(), memory.bytes); // empty: the whole ring again
}

namespace {
vtr::task<void> wait_room(send_ring& ring, std::size_t size, std::span<std::byte>& out) {
  out = co_await ring.room(size);
}
vtr::task<void> room_of(send_ring& ring, std::size_t size, error& thrown) {
  try {
    (void)co_await ring.room(size);
  } catch (const vtr::invalid_argument& e) {
    thrown = e.code();
  }
}
} // namespace

TEST_CASE("async-io send ring: room() waits until release() frees it") {
  vtr::static_storage<64> memory;
  send_ring ring(memory.borrow());
  (void)ring.reserve(48);
  const auto first = ring.commit(48);
  std::span<std::byte> got;
  vtr::start_detached(wait_room(ring, 32, got));
  CHECK(got.empty());
  ring.release(16); // 16 at the end, 16 at the front: not 32 contiguous
  CHECK(got.empty());
  ring.release(first.size() - 16);
  CHECK_EQ(got.size(), 32u);
}

TEST_CASE("async-io send ring: room() for 0 bytes or more than the ring throws") {
  vtr::static_storage<64> memory;
  send_ring ring(memory.borrow());
  error zero{}, over{};
  vtr::start_detached(room_of(ring, 0, zero));
  vtr::start_detached(room_of(ring, 65, over));
  CHECK(zero == error::invalid_argument);
  CHECK(over == error::invalid_argument);
}

// --- reader -------------------------------------------------------------------------------

namespace {

// The steps of the join test, run once everything is fed.
struct join_seen {
  std::string windows[5];
  reader_stats stats[5];
};

vtr::task<void> join_steps(queue_stream& s, join_seen& out) {
  reader<queue_stream> in(s);
  for (int step = 0; step < 5; ++step) {
    (void)co_await in.fill();
    out.windows[step] = std::string(chars_of(in.window()));
    out.stats[step] = in.stats();
    if (step == 1)
      in.consume(9);
    if (step == 3)
      in.consume(7);
  }
}

} // namespace

TEST_CASE("async-io reader: fill joins a buffer by the cheaper copy, or none") {
  vtr::fixed_buffer_pool<16, 8> pool;
  queue_state state(pool);
  queue_stream s(state);
  state.feed("abc");              // becomes the window: no copy
  state.feed("defghijk", 8);      // the window is carried into its headroom
  state.feed("lmnop");            // appended after moving the window to the front
  state.feed("0123456789ABCDEF"); // appended in part; the rest is held
  join_seen seen;
  vtr::start_detached(join_steps(s, seen));
  CHECK_EQ(seen.windows[0], std::string("abc"));
  CHECK_EQ(seen.stats[0].carried_bytes, 0u);
  CHECK_EQ(seen.stats[0].appended_bytes, 0u);
  CHECK_EQ(seen.windows[1], std::string("abcdefghijk"));
  CHECK_EQ(seen.stats[1].carried_bytes, 3u);
  CHECK_EQ(seen.stats[1].appended_bytes, 0u);
  CHECK_EQ(seen.windows[2], std::string("jklmnop"));
  CHECK_EQ(seen.stats[2].moved_bytes, 2u);
  CHECK_EQ(seen.stats[2].appended_bytes, 5u);
  CHECK_EQ(seen.windows[3], std::string("jklmnop012345678"));
  CHECK_EQ(seen.stats[3].appended_bytes, 14u);
  // The held rest joins without a read, the window moved to the front again.
  CHECK_EQ(seen.windows[4], std::string("0123456789ABCDEF"));
  CHECK_EQ(seen.stats[4].moved_bytes, 11u);
  CHECK_EQ(seen.stats[4].appended_bytes, 21u);
  CHECK_EQ(seen.stats[4].reads, 4u);
  CHECK_EQ(state.reads_issued, 4);
  CHECK_EQ(pool.available(), 8u);
}

namespace {

struct parse_seen {
  std::size_t head = 0;
  std::string window;
  bool needed = false;
  bool short_end = true;
  error thrown{};
  bool at_end = false;
  std::uint32_t free_after_consume = 0;
};

vtr::task<void> parse_head(queue_stream& s, parse_seen& out) {
  reader<queue_stream> in(s);
  out.head = *co_await in.until(bytes_of("\r\n\r\n"), 16);
  in.consume(out.head);
  out.needed = *co_await in.need(6);
  out.window = std::string(chars_of(in.window()));
  in.consume(in.window().size());
  out.free_after_consume = s.buffers().available();
  out.short_end = *co_await in.need(1);
  out.at_end = in.at_end();
  try {
    (void)co_await in.need(17);
  } catch (const vtr::invalid_argument& e) {
    out.thrown = e.code();
  }
}

vtr::task<void> until_bounded(queue_stream& s, std::size_t& out, std::size_t& window) {
  reader<queue_stream> in(s);
  out = *co_await in.until(bytes_of("\n"), 8);
  window = in.window().size();
}

} // namespace

TEST_CASE("async-io reader: until() finds a delimiter cut by a buffer seam; need() waits") {
  vtr::fixed_buffer_pool<16, 8> pool;
  queue_state state(pool);
  queue_stream s(state);
  parse_seen seen;
  vtr::start_detached(parse_head(s, seen));
  state.feed("GET /\r");
  state.poll();
  state.feed("\n\r\nbo");
  state.poll();
  CHECK_EQ(seen.head, 9u);
  CHECK(!seen.needed); // needs 6, has 2
  state.feed("dy!!");
  state.poll();
  CHECK(seen.needed);
  CHECK_EQ(seen.window, std::string("body!!"));
  CHECK_EQ(seen.free_after_consume, 8u); // a consumed buffer goes back at once
  state.feed_end();
  state.poll();
  CHECK(!seen.short_end); // the end came first
  CHECK(seen.at_end);
  CHECK(seen.thrown == error::invalid_argument); // more than one buffer
}

TEST_CASE("async-io reader: until() gives 0 when max bytes came without the delimiter") {
  vtr::fixed_buffer_pool<16, 8> pool;
  queue_state state(pool);
  queue_stream s(state);
  state.feed("0123");
  state.feed("456789ab");
  std::size_t found = 99, window = 0;
  vtr::start_detached(until_bounded(s, found, window));
  CHECK_EQ(found, 0u);
  CHECK_EQ(window, 12u); // stopped once 8 came, without another read
  CHECK_EQ(state.reads_issued, 2);
}

namespace {
vtr::task<void> takes(queue_stream& s, std::string& whole, std::string& part, bool& starved,
                      std::uint64_t& copies) {
  reader<queue_stream> in(s);
  (void)co_await in.fill();
  outcome<vtr::lease> first = in.take(3);
  part = std::string(chars_of(first->bytes()));
  outcome<vtr::lease> rest = in.take(100);
  whole = std::string(chars_of(rest->bytes()));
  (void)co_await in.fill();
  vtr::lease hold[8];
  for (auto& buffer : hold)
    buffer = s.buffers().try_acquire();
  outcome<vtr::lease> none = in.take(1);
  starved = !none && none.error() == error::no_buffer_space;
  copies = in.stats().taken_copies;
}
} // namespace

TEST_CASE("async-io reader: take() hands the whole window over and copies a part") {
  vtr::fixed_buffer_pool<16, 8> pool;
  queue_state state(pool);
  queue_stream s(state);
  state.feed("abcdefgh");
  state.feed("ij");
  std::string whole, part;
  bool starved = false;
  std::uint64_t copies = 0;
  vtr::start_detached(takes(s, whole, part, starved, copies));
  CHECK_EQ(part, std::string("abc"));
  CHECK_EQ(whole, std::string("defgh"));
  CHECK(starved); // a part to copy, and the source empty
  CHECK_EQ(copies, 1u);
  CHECK_EQ(pool.available(), 8u);
}

namespace {
vtr::task<void> append_steps(queue_stream& s, vtr::lease storage) {
  auto* address = storage.storage();
  reader<queue_stream, append> in(s, std::move(storage));
  CHECK(*co_await in.need(20)); // source buffers are only 16 bytes
  CHECK_EQ(chars_of(in.window()), std::string_view("abcdefghijklmnopqrstuvwx"));
  CHECK_EQ(in.window().data(), address);
  in.consume(20);
  CHECK(*co_await in.need(16)); // compacts the retained four bytes
  CHECK_EQ(chars_of(in.window()), std::string_view("uvwxyz0123456789ABCD"));
  CHECK_EQ(in.stats().moved_bytes, 4u);
  auto oversized = in.take(20); // source cannot hold this copy
  CHECK(!oversized && oversized.error() == error::no_buffer_space);
  CHECK_EQ(in.window().size(), 20u);
  auto part = in.take(4);
  CHECK(part && chars_of(part->bytes()) == "uvwx");
  auto rest = in.take(16);
  CHECK(rest && chars_of(rest->bytes()) == "yz0123456789ABCD");
  CHECK_EQ(in.window().data(), address); // even whole-window take retains storage
  CHECK(in.window().empty());
  CHECK(*co_await in.fill());
  CHECK_EQ(chars_of(in.window()), std::string_view("!"));
  CHECK_EQ(in.window().data(), address);
  in.consume(1);
  CHECK(!*co_await in.fill());
  CHECK(in.at_end());
  bool refused = false;
  try {
    (void)co_await in.need(33);
  } catch (const vtr::invalid_argument&) {
    refused = true;
  }
  CHECK(refused);
}
} // namespace

TEST_CASE("async-io reader: append retains caller storage across reads consumes and takes") {
  vtr::fixed_buffer_pool<16, 8> pool;
  vtr::fixed_buffer_pool<32, 1> windows;
  queue_state state(pool);
  queue_stream s(state);
  state.feed("abcdefghijklmnop");
  state.feed("qrstuvwx");
  state.feed("yz0123456789ABCD");
  state.feed("!");
  state.feed_end();
  vtr::start_detached(append_steps(s, windows.try_acquire()));
  CHECK_EQ(pool.available(), 8u);
  CHECK_EQ(windows.available(), 1u);
}

namespace {
vtr::task<void> append_seams(queue_stream& s, vtr::lease storage) {
  reader<queue_stream, append> in(s, std::move(storage));
  CHECK_EQ(*co_await in.until(bytes_of("\r\n"), 20), 13u);
  CHECK_EQ(in.window().size(), 20u);
  const auto reads = in.stats().reads;
  in.consume(13);
  CHECK(*co_await in.fill()); // joins bytes held beyond the caller window
  CHECK_EQ(in.stats().reads, reads);
  CHECK_EQ(chars_of(in.window()), std::string_view("0123456789ABCDE"));
  CHECK(*co_await in.need(16));
  CHECK_EQ(chars_of(in.window()), std::string_view("0123456789ABCDEF"));
  in.consume(16);
  CHECK_EQ(*co_await in.until(bytes_of("?"), 20), 0u);
  CHECK(in.at_end());
}
vtr::task<void> append_canceled(queue_stream& s, vtr::lease storage, cancel_token token,
                                error& result) {
  reader<queue_stream, append> in(s, std::move(storage));
  auto done = co_await in.fill(token);
  CHECK(!done);
  result = done.error();
  CHECK(in.window().empty());
}
} // namespace

TEST_CASE("async-io reader: append handles prefilled seams and held remainder") {
  vtr::fixed_buffer_pool<16, 8> pool;
  vtr::fixed_buffer_pool<20, 1> windows;
  queue_state state(pool);
  queue_stream s(state);
  auto storage = windows.try_acquire();
  std::memcpy(storage.append(10).data(), "abcdefghij", 10);
  state.feed("k\r");
  state.feed("\n0123456789ABCDE");
  state.feed("F");
  state.feed_end();
  vtr::start_detached(append_seams(s, std::move(storage)));
  CHECK_EQ(pool.available(), 8u);
  CHECK_EQ(windows.available(), 1u);
}

TEST_CASE("async-io reader: append forwards read cancellation without losing storage") {
  vtr::fixed_buffer_pool<16, 8> pool;
  vtr::fixed_buffer_pool<32, 1> windows;
  queue_state state(pool);
  queue_stream s(state);
  cancel_source stop;
  error result{};
  vtr::start_detached(append_canceled(s, windows.try_acquire(), stop.token(), result));
  CHECK_EQ(windows.available(), 0u);
  stop.request_cancel();
  state.poll();
  CHECK(result == error::canceled);
  CHECK_EQ(windows.available(), 1u);
}

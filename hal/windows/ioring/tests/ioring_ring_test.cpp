// The ring itself (decision 0212): what it refuses to be made from, who owns a buffer until
// when, full queues, and sharing the port's wait. A pipe's read stays under way until the
// test puts bytes in it; one that is served ends short, as io_failure.
#include "ioring_fixtures.hpp"

#include "../src/system.hpp"

#include <array>
#include <vtr/iocp/net.hpp>

using namespace vtr;
using namespace vtr::ioring::testing;

namespace {
struct refusal {
  thrown kind = thrown::none;
  io::error code{};
};
refusal make(iocp::port& p, const ioring::ring_options& o) {
  try {
    const ioring::ring r(p, o);
  } catch (const vtr::failure& e) {
    return {kind_of(e), e.code()};
  }
  return {};
}
bool unsupported(const refusal& r) {
  return r.kind == thrown::invalid_argument && r.code == io::error::unsupported;
}

struct ring_fixture {
  explicit ring_fixture(const ioring::ring_options& o = {}) : files(std::in_place, events, o) {}
  iocp::port events;
  fixed_buffer_pool<2048, 16> pool;
  std::optional<ioring::ring> files;
  lease buffer() { return pool.try_acquire(); }
  template <class F>
  bool turn(F done) {
    return turn_until(events, done);
  }
};
} // namespace

TEST_CASE("ioring ring: a Windows whose rings do not write files is refused when the ring is "
          "made") {
  iocp::port p;
  const unsigned before = open_handles();
  CHECK(unsupported(make(p, {.version = 1})));
  CHECK(unsupported(make(p, {.version = 2})));
  CHECK_EQ(open_handles(), before);
  CHECK(make(p, {.version = 300}).kind == thrown::none);
}

TEST_CASE("ioring ring: a Windows without I/O rings, or without the version asked for, is "
          "refused when the ring is made") {
  iocp::port p;
  CHECK(unsupported(make(p, {.version = 1'000'000})));
  const replaced gone(ioring::functions().create, nullptr);
  CHECK(unsupported(make(p, {})));
}

TEST_CASE("ioring ring: refuses a queue of no entries or too many") {
  iocp::port p;
  for (const std::uint32_t entries : {0u, 65537u}) {
    const auto r = make(p, {.entries = entries});
    CHECK(r.kind == thrown::invalid_argument);
    CHECK(r.code == io::error::invalid_argument);
  }
}

TEST_CASE("ioring ring: a ring destroyed with a read under way ends it before the buffer is free") {
  ring_fixture f;
  pipe_reads pipe(*f.files);
  ending e;
  lease buffer = f.buffer();
  buffer.append(64); // past what the pool keeps in a free buffer
  const std::byte* memory = buffer.spare().data();
  buffer.spare()[0] = std::byte{0x55};
  start_detached(pipe.read(std::move(buffer), &e));
  f.events.poll(); // Windows has it
  CHECK_EQ(f.files->in_flight(), 1u);
  f.files.reset();
  CHECK(e.done);
  CHECK(e.code == io::error::canceled);
  CHECK_EQ(f.pool.available(), 16u);
  // Windows writes there no more: the bytes stay in the pipe.
  REQUIRE(pipe.source.put("late"));
  f.events.wait(now() + time::milliseconds(20));
  CHECK(memory[0] == std::byte{0x55});
}

TEST_CASE("ioring ring: a ring destroyed with a flush under way waits for it") {
  file_fixture f;
  ending e;
  static PTP_SIMPLE_CALLBACK work;
  const replaced slow(
      ioring::functions().start_work,
      +[](PTP_SIMPLE_CALLBACK run, PVOID with, PTP_CALLBACK_ENVIRON around) {
        work = run;
        return ::TrySubmitThreadpoolCallback(
            [](PTP_CALLBACK_INSTANCE i, PVOID slot) {
              ::Sleep(20);
              work(i, slot);
            },
            with, around);
      });
  {
    ioring::ring files(f.events);
    auto dev = ioring::block_file::open(files, f.scratch.path());
    start_detached(flush_all(dev, &e));
    dev.close();
    CHECK(!e.done);
  }
  CHECK(e.done);
  CHECK(e.status.has_value()); // it came to its end before the close did anything
}

TEST_CASE("ioring ring: a port goes on after a ring that waited on it is gone") {
  ring_fixture f;
  pipe_reads pipe(*f.files);
  ending e;
  start_detached(pipe.read(f.buffer(), &e));
  f.events.wait(now() + time::milliseconds(5)); // the ring asked the port for a packet
  CHECK_EQ(f.files->stats().packets, 1u);
  CHECK(!e.done);
  f.files.reset();
  CHECK(e.done);
  const auto dequeues = f.events.stats().dequeues;
  f.events.poll();
  CHECK_EQ(f.events.stats().dequeues, dequeues); // no packet is expected any more
  f.events.wait(now() + time::milliseconds(5));
}

TEST_CASE("ioring ring: a port goes on after a ring's packet came") {
  ring_fixture f;
  pipe_reads pipe(*f.files);
  ending e;
  start_detached(pipe.read(f.buffer(), &e));
  f.events.wait(now() + time::milliseconds(5));
  REQUIRE(pipe.source.put("x"));
  f.events.wait(time::instant::max()); // the packet ends it
  REQUIRE(e.done);
  const auto dequeues = f.events.stats().dequeues;
  f.events.poll();
  CHECK_EQ(f.events.stats().dequeues, dequeues); // nothing is to come
}

TEST_CASE("ioring ring: a canceled read ends as canceled, and only from the port") {
  ring_fixture f;
  pipe_reads pipe(*f.files);
  io::cancel_source stop;
  ending e;
  start_detached(pipe.read(f.buffer(), &e, stop.token()));
  f.events.poll();
  stop.request_cancel();
  CHECK(!e.done);
  CHECK_EQ(f.pool.available(), 15u);
  CHECK(f.turn([&] { return e.done; }));
  CHECK(!e.status);
  CHECK(e.code == io::error::canceled);
  CHECK(e.kind == thrown::none);
  CHECK_EQ(f.pool.available(), 16u);
  CHECK_EQ(f.files->stats().cancels, 1u);
}

TEST_CASE("ioring ring: a read canceled and then closed is asked to end once") {
  ring_fixture f;
  pipe_reads pipe(*f.files);
  io::cancel_source stop;
  ending e;
  start_detached(pipe.read(f.buffer(), &e, stop.token()));
  f.events.poll();
  stop.request_cancel();
  pipe.file.close();
  CHECK_EQ(f.files->stats().cancels, 1u);
  CHECK(f.turn([&] { return f.files->in_flight() == 0; }));
  CHECK(e.code == io::error::closed);
}

TEST_CASE("ioring ring: an abandoned read keeps its buffer until Windows lets go") {
  ring_fixture f;
  pipe_reads pipe(*f.files);
  ending e;
  {
    auto t = pipe.read(f.buffer(), &e);
    t.handle().resume();
    f.events.poll();
    CHECK_EQ(f.files->in_flight(), 1u);
  } // the coroutine is destroyed: the ring asks for the operation's end
  CHECK_EQ(f.pool.available(), 15u);
  CHECK(f.turn([&] { return f.files->in_flight() == 0; }));
  CHECK_EQ(f.pool.available(), 16u);
  CHECK(!e.done);
}

TEST_CASE("ioring ring: closing a file ends its reads as closed, and its handle after the last") {
  ring_fixture f;
  pipe_reads pipe(*f.files);
  std::array<ending, 2> reads;
  start_detached(pipe.read(f.buffer(), &reads[0]));
  f.events.poll(); // Windows has this one, and the next is still queued
  start_detached(pipe.read(f.buffer(), &reads[1]));
  const unsigned before = open_handles();
  pipe.file.close();
  CHECK_EQ(open_handles(), before); // both requests name it
  CHECK(f.turn([&] { return reads[0].done && reads[1].done; }));
  for (const ending& e : reads) {
    CHECK(!e.status);
    CHECK(e.code == io::error::closed);
    CHECK(e.kind == thrown::state_conflict);
  }
  CHECK_EQ(open_handles(), before - 1);
  CHECK_EQ(f.pool.available(), 16u);
}

TEST_CASE("ioring ring: a file moved with reads under way takes them along") {
  ring_fixture f;
  pipe_reads pipe(*f.files);
  std::array<ending, 2> reads;
  for (ending& e : reads)
    start_detached(pipe.read(f.buffer(), &e));
  f.events.poll();
  ioring::file_handle moved = std::move(pipe.file);
  CHECK(!pipe.file.valid());
  CHECK(moved.valid());
  REQUIRE(pipe.source.put("x"));
  CHECK(f.turn([&] { return reads[0].done; }));
  CHECK(!reads[1].done);
  moved.close();
  CHECK(f.turn([&] { return reads[1].done; }));
  CHECK(reads[1].code == io::error::closed);
}

TEST_CASE("ioring ring: full queues refuse the next operation at once and serve again after") {
  ring_fixture f({.entries = 1});
  pipe_reads pipe(*f.files);
  CHECK_EQ(f.files->entries(), 8u); // the least Windows makes
  std::array<ending, 9> reads;
  for (ending& e : reads)
    start_detached(pipe.read(f.buffer(), &e));
  CHECK_EQ(f.files->in_flight(), 8u);
  ending& last = reads.back();
  CHECK(last.done);
  CHECK(!last.status);
  CHECK(last.code == io::error::no_buffer_space);
  CHECK_EQ(f.pool.available(), 8u);
  REQUIRE(pipe.source.put("x"));
  CHECK(f.turn([&] { return reads[0].done; }));
  start_detached(pipe.read(f.buffer(), &last));
  CHECK(!last.done);
  CHECK_EQ(f.files->in_flight(), 8u);
}

TEST_CASE("ioring ring: closing a file cancels its operations in a full ring") {
  ring_fixture f({.entries = 8});
  pipe_reads pipe(*f.files);
  std::array<ending, 9> reads; // the last is refused
  for (ending& e : reads)
    start_detached(pipe.read(f.buffer(), &e));
  REQUIRE(reads.back().done);
  pipe.file.close();
  CHECK(f.turn([&] { return f.files->in_flight() == 0; }));
  for (std::size_t i = 0; i < 8; ++i)
    CHECK(reads[i].code == io::error::closed);
  CHECK_EQ(f.pool.available(), 16u);
}

TEST_CASE("ioring ring: a full ring destroyed cancels everything in it") {
  ring_fixture f({.entries = 8});
  pipe_reads pipe(*f.files);
  std::array<ending, 9> reads; // the last is refused
  for (ending& e : reads)
    start_detached(pipe.read(f.buffer(), &e));
  REQUIRE(reads.back().done);
  f.files.reset();
  for (const ending& e : reads)
    CHECK(e.done);
  CHECK_EQ(f.pool.available(), 16u);
}

TEST_CASE("ioring ring: a pass submits everything queued since the last at once") {
  ring_fixture f;
  pipe_reads pipe(*f.files);
  std::array<ending, 8> reads;
  for (ending& e : reads)
    start_detached(pipe.read(f.buffer(), &e));
  CHECK_EQ(f.files->stats().submissions, 0u);
  f.events.poll();
  CHECK_EQ(f.files->stats().submissions, 1u);
  f.events.poll();
  CHECK_EQ(f.files->stats().submissions, 1u); // nothing new, nothing to submit
}

TEST_CASE("ioring ring: a submission Windows has no memory for is tried again, without a spin") {
  static int calls;
  static decltype(&::SubmitIoRing) real;
  calls = 0;
  real = ioring::functions().submit;
  const replaced failing(
      ioring::functions().submit, +[](HIORING ring, UINT32 wait, UINT32 ms, UINT32* taken) {
        return ++calls <= 3 ? E_OUTOFMEMORY : real(ring, wait, ms, taken);
      });
  file_fixture f;
  ending e;
  start_detached(read_into(f.dev, 0, f.buffer(), &e));
  const auto start = now();
  while (!e.done && calls < 100)
    f.events.wait(time::instant::max()); // nothing else would end this wait
  CHECK(e.status && *e.status == 512u);
  CHECK_EQ(calls, 4);
  CHECK(now() - start >= time::milliseconds(3));
}

TEST_CASE("ioring ring: a wait without a deadline ends with a file's completion") {
  ring_fixture f;
  pipe_reads pipe(*f.files);
  ending e;
  start_detached(pipe.read(f.buffer(), &e));
  f.events.wait(now() + time::milliseconds(5));
  CHECK(!e.done);
  REQUIRE(pipe.source.put("x"));
  f.events.wait(time::instant::max());
  CHECK(e.done);
  CHECK_EQ(f.files->stats().packets, 1u);
}

namespace {
task<void> read_until(file_fixture& f, const bool& stop) {
  while (!stop)
    (void)co_await f.dev.read_blocks(0, 1, f.buffer());
}
task<void> receive(iocp::udp_socket& s, lease to, bool* out) {
  auto c = co_await s.receive_from(std::move(to));
  *out = c.status.has_value();
}
task<void> send(iocp::udp_socket& s, lease from, io::ipv4_endpoint to) {
  (void)co_await s.send_to(std::move(from), to);
}
} // namespace

TEST_CASE("ioring ring: a busy file and a socket are both served by one port") {
  file_fixture f;
  const io::ipv4_endpoint loopback{io::ipv4_address::from_octets(127, 0, 0, 1), 0};
  iocp::port senders; // of its own, or the send's end would turn the port's loop
  auto a = iocp::udp_socket::bind(senders, loopback);
  auto b = iocp::udp_socket::bind(f.events, loopback);
  bool stop = false;
  bool arrived = false;
  start_detached(read_until(f, stop));
  start_detached(receive(b, f.buffer(), &arrived));
  start_detached(send(a, f.filled(16, 1), b.local_endpoint()));
  for (int i = 0; i < 1000 && !arrived; ++i)
    f.events.wait(time::instant::max());
  CHECK(arrived);
  senders.poll();
  stop = true;
  CHECK(turn_until(f.events, [&] { return f.files.in_flight() == 0; }));
}

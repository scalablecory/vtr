// Memory registered with the ring (ring::register_memory): which transfers use it, what a
// refusal leaves, and regions added while transfers are under way.
#include "ioring_fixtures.hpp"

#include "../src/system.hpp"

#include <array>
#include <vtr/io/testing/block_contract.hpp>

using namespace vtr;
using namespace vtr::ioring::testing;

namespace {
constexpr std::uint32_t block = 4096;
constexpr ioring::block_options unbuffered{.block_size = block, .direct = true};

// Pages of the test's own; `usable` or only reserved, which Windows does not register.
struct pages {
  std::span<std::byte> bytes;
  explicit pages(std::size_t size, bool usable = true)
      : bytes(static_cast<std::byte*>(::VirtualAlloc(
                  nullptr, size, usable ? MEM_RESERVE | MEM_COMMIT : MEM_RESERVE, PAGE_READWRITE)),
              size) {
    REQUIRE(bytes.data() != nullptr);
  }
  pages(const pages&) = delete;
  pages& operator=(const pages&) = delete;
  ~pages() { ::VirtualFree(bytes.data(), 0, MEM_RELEASE); }
};

// While `hold` is set, the rings see no completion.
struct late_answers {
  static inline bool hold;
  static inline decltype(&::PopIoRingCompletion) real;
  static HRESULT pop(HIORING ring, IORING_CQE* out) { return hold ? S_FALSE : real(ring, out); }
  replaced<decltype(real)> late;
  late_answers() : late((real = ioring::functions().pop, ioring::functions().pop), &pop) {
    hold = false;
  }
};

// Turns the loop until `bytes` are registered.
bool registered(iocp::port& p, const ioring::ring& r, std::size_t bytes) {
  return turn_until(p, [&] { return r.registered_bytes() == bytes; });
}

// Writes `value` to block `at` out of `memory`, reads it back into the same place, and says
// whether both moved the whole block and the bytes came from there.
bool round_trip(file_fixture& f, std::uint64_t at, std::span<std::byte> memory, int value) {
  ending wrote, read;
  lease from = lease::borrow(memory);
  std::memset(from.append(block).data(), value, block);
  if (!f.run(write_from(f.dev, at, std::move(from), &wrote)))
    return false;
  std::memset(memory.data(), 0, block);
  if (!f.run(read_into(f.dev, at, lease::borrow(memory), &read)))
    return false;
  return wrote.status == block && read.status == block &&
         f.scratch.byte_at(at * block + block - 1) == value && memory[0] == std::byte(value) &&
         memory[block - 1] == std::byte(value);
}
} // namespace

TEST_CASE("ioring registered: passes the block contract with its buffers registered") {
  file_fixture f(unbuffered);
  f.files.register_memory(f.memory);
  REQUIRE(registered(f.events, f.files, sizeof f.memory));
  for (const char* name : io::testing::block_case_names) {
    const auto r = io::testing::run_block_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  block contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
  }
  CHECK(f.files.stats().registered > 0u);
}

TEST_CASE("ioring registered: a transfer uses the registration when its whole buffer is in it") {
  const pages memory(8 * block);
  file_fixture f({.block_size = block});
  // The middle: blocks 2 to 5 of the eight.
  f.files.register_memory(memory.bytes.subspan(2 * block, 4 * block));
  CHECK_EQ(f.files.registered_bytes(), 0u); // not before the port's next pass
  REQUIRE(registered(f.events, f.files, 4 * block));
  struct where {
    std::size_t offset;
    bool inside;
  };
  std::uint64_t used = 0;
  int value = 1;
  for (const where w : {where{2 * block, true},
                        {3 * block + 512, true},
                        {5 * block, true},
                        {block, false},
                        {2 * block - 1, false},
                        {5 * block + 1, false},
                        {6 * block, false}}) {
    CHECK(round_trip(f, 7, memory.bytes.subspan(w.offset, block), value++));
    used += w.inside ? 2 : 0;
    CHECK_EQ(f.files.stats().registered, used);
  }
}

TEST_CASE("ioring registered: a region is added while a read is under way in another") {
  const pages first(block), second(2 * block);
  file_fixture f(unbuffered);
  pipe_reads pipe(f.files);
  f.files.register_memory(first.bytes);
  REQUIRE(registered(f.events, f.files, block));
  ending e;
  start_detached(pipe.read(lease::borrow(first.bytes), &e));
  f.events.poll(); // Windows has it
  CHECK_EQ(f.files.stats().registered, 1u);
  f.files.register_memory(second.bytes);
  REQUIRE(registered(f.events, f.files, 3 * block));
  CHECK(!e.done);
  CHECK(round_trip(f, 3, second.bytes.subspan(block), 9));
  CHECK_EQ(f.files.stats().registered, 3u);
  REQUIRE(pipe.source.put("in time"));
  CHECK(turn_until(f.events, [&] { return e.done; }));
  CHECK(std::memcmp(first.bytes.data(), "in time", 7) == 0);
}

TEST_CASE("ioring registered: memory that Windows refuses is used unregistered, and the rest "
          "is registered again") {
  late_answers answers;
  const pages good(2 * block), bad(block, false), later(block);
  file_fixture f(unbuffered);
  f.files.register_memory(good.bytes);
  REQUIRE(registered(f.events, f.files, 2 * block));
  f.files.register_memory(bad.bytes);
  f.files.register_memory(later.bytes);
  // One transfer just before the refused request, and one after it, before the ring knows the
  // answer: both go through.
  ending beside[2];
  late_answers::hold = true;
  for (ending& e : beside) {
    lease from = lease::borrow(good.bytes);
    from.append(block);
    start_detached(write_from(f.dev, 0, std::move(from), &e));
    f.events.poll();
  }
  late_answers::hold = false;
  REQUIRE(registered(f.events, f.files, 3 * block));
  CHECK(turn_until(f.events, [&] { return beside[0].done && beside[1].done; }));
  CHECK(beside[0].status == block);
  CHECK(beside[1].status == block);
  CHECK_EQ(f.files.stats().refusals, 1u);
  const std::uint64_t before = f.files.stats().registered;
  CHECK(round_trip(f, 1, good.bytes.subspan(block), 3));
  CHECK(round_trip(f, 2, later.bytes, 4));
  CHECK_EQ(f.files.stats().registered, before + 4);
}

TEST_CASE("ioring registered: a Windows that registers nothing more serves every transfer") {
  static bool refuse;
  static decltype(&::BuildIoRingRegisterBuffers) real;
  refuse = false;
  real = ioring::functions().register_buffers;
  const replaced spy(
      ioring::functions().register_buffers,
      +[](HIORING ring, UINT32 count, const IORING_BUFFER_INFO* all, UINT_PTR data) {
        return refuse ? E_OUTOFMEMORY : real(ring, count, all, data);
      });
  const pages memory(2 * block);
  file_fixture f(unbuffered);
  f.files.register_memory(memory.bytes.first(block));
  REQUIRE(registered(f.events, f.files, block));
  refuse = true;
  f.files.register_memory(memory.bytes.last(block));
  // The new region, then what was registered before.
  CHECK(turn_until(f.events, [&] { return f.files.stats().refusals == 2; }));
  CHECK_EQ(f.files.registered_bytes(), 0u);
  CHECK(round_trip(f, 0, memory.bytes.first(block), 5));
  CHECK(round_trip(f, 1, memory.bytes.last(block), 6));
  CHECK_EQ(f.files.stats().registered, 0u);
  CHECK_EQ(f.files.stats().refusals, 2u); // not asked again and again
}

TEST_CASE("ioring registered: regions named while Windows has a request wait for its answer") {
  late_answers answers;
  const pages memory(6 * block);
  file_fixture f(unbuffered);
  f.files.register_memory(memory.bytes.first(block));
  late_answers::hold = true;
  f.events.poll(); // asked, and the answer not seen
  CHECK_EQ(f.files.in_flight(), 1u);
  f.files.register_memory(memory.bytes.subspan(block, 2 * block));
  f.files.register_memory(memory.bytes.subspan(3 * block, 3 * block));
  CHECK_EQ(f.files.registered_bytes(), 0u);
  ending e;
  start_detached(read_into(f.dev, 0, lease::borrow(memory.bytes.first(block)), &e));
  f.events.poll();
  late_answers::hold = false;
  REQUIRE(registered(f.events, f.files, 6 * block));
  CHECK(turn_until(f.events, [&] { return e.done; }));
  CHECK(e.status == block);
  CHECK_EQ(f.files.stats().registered, 0u); // its buffer was not registered yet
  CHECK(round_trip(f, 0, memory.bytes.last(block), 8));
  CHECK_EQ(f.files.stats().registered, 2u);
}

TEST_CASE("ioring registered: with full queues a region waits for room") {
  const pages memory(block);
  file_fixture f({}, {.entries = 8});
  pipe_reads pipe(f.files);
  std::array<ending, 8> reads;
  for (ending& e : reads)
    start_detached(pipe.read(f.buffer(), &e));
  f.events.poll();
  f.files.register_memory(memory.bytes);
  for (int i = 0; i < 3; ++i)
    f.events.poll();
  CHECK_EQ(f.files.registered_bytes(), 0u);
  CHECK_EQ(f.files.in_flight(), 8u);
  pipe.file.close(); // its cancels still have their places
  CHECK(registered(f.events, f.files, block));
  CHECK(turn_until(f.events, [&] { return f.files.in_flight() == 0; }));
  for (const ending& e : reads)
    CHECK(e.code == io::error::closed);
}

TEST_CASE("ioring registered: a ring goes with a region that Windows was never asked for") {
  const pages memory(block);
  iocp::port events;
  {
    ioring::ring files(events);
    files.register_memory(memory.bytes);
  }
  CHECK(!events.poll());
}

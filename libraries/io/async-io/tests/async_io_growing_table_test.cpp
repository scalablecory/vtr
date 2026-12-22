// io::growing_op_table: slots in chunks from a page source, taken as operations need them,
// given back when wholly free (one spare kept), refused at once when the source refuses.
#include <vtr/io/growing_op_table.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <cstddef>
#include <new>
#include <vector>

using namespace vtr::io;

namespace {

// Heap runs, counted, refused once `allowed` are out (negative: never refused).
struct counting_pages {
  int allowed = -1;
  int out = 0;
  int taken = 0; // every take that succeeded, given back or not
  static void* take(void* ctx, std::size_t bytes) noexcept {
    auto* self = static_cast<counting_pages*>(ctx);
    if (self->allowed >= 0 && self->out >= self->allowed)
      return nullptr;
    ++self->out;
    ++self->taken;
    return ::operator new(bytes, std::align_val_t{64}, std::nothrow);
  }
  static void give(void* ctx, void* memory, std::size_t) noexcept {
    --static_cast<counting_pages*>(ctx)->out;
    ::operator delete(memory, std::align_val_t{64});
  }
  op_page_source source() noexcept { return {this, &take, &give}; }
};

using table = growing_op_table<int>;
constexpr std::uint32_t per = table::per_chunk;

} // namespace

TEST_CASE("async-io growing table: holds nothing until the first allocate, then a chunk and "
          "its directory") {
  counting_pages pages;
  {
    table t(pages.source());
    CHECK_EQ(pages.out, 0);
    CHECK_EQ(t.capacity(), 0u);
    auto* s = t.allocate();
    REQUIRE(s != nullptr);
    CHECK_EQ(pages.out, 2); // the directory and one chunk
    CHECK_EQ(t.capacity(), std::size_t{per});
    t.release(*s);
  }
  CHECK_EQ(pages.out, 0);
}

TEST_CASE("async-io growing table: grows past a chunk with every slot where it was") {
  counting_pages pages;
  table t(pages.source());
  std::vector<table::slot*> slots;
  for (std::uint32_t i = 0; i < 5 * per; ++i) { // past the first directory of 4 entries
    auto* s = t.allocate();
    REQUIRE(s != nullptr);
    s->payload = static_cast<int>(i);
    slots.push_back(s);
  }
  CHECK_EQ(t.chunks_held(), 5u);
  CHECK_EQ(t.in_use(), std::size_t{5 * per});
  for (std::uint32_t i = 0; i < slots.size(); ++i) {
    CHECK(t.lookup(t.id_of(*slots[i])) == slots[i]); // the directory moved, the slots did not
    CHECK_EQ(slots[i]->payload, static_cast<int>(i));
  }
  for (auto* s : slots)
    t.release(*s);
}

TEST_CASE("async-io growing table: a wholly free chunk goes back, keeping one spare") {
  counting_pages pages;
  table t(pages.source());
  std::vector<table::slot*> slots;
  for (std::uint32_t i = 0; i < 3 * per; ++i)
    slots.push_back(t.allocate());
  CHECK_EQ(t.chunks_held(), 3u);
  for (auto* s : slots)
    t.release(*s);
  CHECK_EQ(t.chunks_held(), 1u);
  CHECK_EQ(pages.out, 2); // the spare and the directory
  // The spare serves the next chunk's worth without a take.
  const int before = pages.taken;
  slots.clear();
  for (std::uint32_t i = 0; i < per; ++i)
    slots.push_back(t.allocate());
  CHECK_EQ(pages.taken, before);
  for (auto* s : slots)
    t.release(*s);
}

TEST_CASE("async-io growing table: an id from a chunk given back matches nothing, then or "
          "after the chunk is taken again") {
  counting_pages pages;
  table t(pages.source());
  std::vector<table::slot*> first, second;
  for (std::uint32_t i = 0; i < per; ++i)
    first.push_back(t.allocate());
  for (std::uint32_t i = 0; i < per; ++i)
    second.push_back(t.allocate());
  const op_id old = t.id_of(*first.front());
  for (auto* s : second)
    t.release(*s); // the spare: still held
  for (auto* s : first)
    t.release(*s); // a second wholly free chunk: given back
  CHECK_EQ(t.chunks_held(), 1u);
  CHECK(t.lookup(old) == nullptr);
  CHECK(t.complete(old, 0) == std::coroutine_handle<>{});
  CHECK_EQ(t.stats().stale_completions, 1u);
  // Take both chunks again: whichever slot has the old index has a newer generation.
  std::vector<table::slot*> again;
  for (std::uint32_t i = 0; i < 2 * per; ++i)
    again.push_back(t.allocate());
  CHECK(t.lookup(old) == nullptr);
  for (auto* s : again)
    if (s->index == old.index)
      CHECK(s->generation != old.generation);
  for (auto* s : again)
    t.release(*s);
}

TEST_CASE("async-io growing table: a refused chunk is a refused slot, at once and counted") {
  counting_pages pages{.allowed = 2};
  table t(pages.source());
  std::vector<table::slot*> slots;
  for (std::uint32_t i = 0; i < per; ++i)
    slots.push_back(t.allocate());
  CHECK(t.allocate() == nullptr);
  CHECK(t.allocate() == nullptr);
  CHECK_EQ(t.stats().exhausted, 2u);
  t.release(*slots.back());
  slots.pop_back();
  auto* s = t.allocate(); // a freed slot serves again
  CHECK(s != nullptr);
  slots.push_back(s);
  for (auto* o : slots)
    t.release(*o);
}

TEST_CASE("async-io growing table: nothing is given back inside a walk, and the walk sees "
          "every live slot") {
  counting_pages pages;
  table t(pages.source());
  std::vector<table::slot*> slots;
  for (std::uint32_t i = 0; i < 3 * per; ++i)
    slots.push_back(t.allocate());
  std::size_t seen = 0;
  std::uint32_t fewest_held = 3;
  t.for_each_live([&](table::slot& s) {
    ++seen;
    t.release(s); // a release in the walk: its chunk stays until the walk ends
    fewest_held = std::min(fewest_held, t.chunks_held());
  });
  CHECK_EQ(seen, std::size_t{3 * per});
  CHECK_EQ(fewest_held, 3u);
  CHECK_EQ(t.in_use(), 0u);
  CHECK_EQ(t.chunks_held(), 1u); // trimmed after it
}

TEST_CASE("async-io growing table: a lease in a slot goes back to its pool when the table is "
          "destroyed") {
  vtr::fixed_buffer_pool<64, 1> pool;
  counting_pages pages;
  {
    table t(pages.source());
    auto* s = t.allocate();
    s->buffer = pool.try_acquire();
    t.abandon(*s);
    CHECK_EQ(pool.available(), 0u);
  }
  CHECK_EQ(pool.available(), 1u);
  CHECK_EQ(pages.out, 0);
}

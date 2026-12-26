// What the default pool pays to give a burst's memory back (decision 0235), counted in
// blocks looked at and never in time: in all, in one free, in every order of freeing, and
// nothing for a load that stays level. With the parts it is made of: the carver's count in
// two parts and its chunk list (detail/chunk_carver.hpp), and the parked blocks
// (detail/parked_blocks.hpp).
#include <vtr/allocators/detail/chunk_carver.hpp>
#include <vtr/allocators/detail/free_block.hpp>
#include <vtr/allocators/detail/parked_blocks.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/testing/testing.hpp>

#include <algorithm>
#include <cstring>
#include <new>
#include <random>
#include <thread>
#include <vector>

using namespace vtr::alloc;

namespace {

// A source of aligned blocks that counts what is out.
struct counted_source {
  long* out;
  void* allocate(std::size_t n, std::size_t align = natural) noexcept {
    void* p = ::operator new(n, std::align_val_t{resolve_alignment(n, align)}, std::nothrow);
    if (p)
      ++*out;
    return p;
  }
  void deallocate(void* p, std::size_t n, std::size_t align = natural) noexcept {
    --*out;
    ::operator delete(p, std::align_val_t{resolve_alignment(n, align)});
  }
};

constexpr std::size_t small_chunk = 8192;
using counted = pool_detail::chunk_carver<counted_source, local>;

struct block {
  void* at;
  std::size_t size;
};
enum class order : unsigned char { first_in_first_out, last_in_first_out, shuffled, strided };

std::uintptr_t pool_chunk(const void* p) {
  return reinterpret_cast<std::uintptr_t>(p) & ~std::uintptr_t{VTR_ALLOC_CPU_CHUNK_BYTES - 1};
}

// `n` blocks, their sizes from `sizes` in turn.
std::vector<block> take_burst(std::size_t n, const std::vector<std::size_t>& sizes) {
  std::vector<block> blocks;
  blocks.reserve(n);
  for (std::size_t i = 0; i < n; ++i) {
    const std::size_t size = sizes[i % sizes.size()];
    blocks.push_back({default_pool::allocate(size), size});
    REQUIRE(blocks.back().at);
  }
  return blocks;
}

void arrange(std::vector<block>& blocks, order how) {
  if (how == order::last_in_first_out)
    std::reverse(blocks.begin(), blocks.end());
  if (how == order::shuffled)
    std::shuffle(blocks.begin(), blocks.end(), std::mt19937(7));
  if (how == order::strided) { // each block far from the one before: 0, 997, 1994, ...
    std::vector<block> strided;
    for (std::size_t start = 0; start < 997; ++start)
      for (std::size_t i = start; i < blocks.size(); i += 997)
        strided.push_back(blocks[i]);
    blocks.swap(strided);
  }
}

// Frees `blocks` one by one; the most blocks one free looked at.
std::size_t free_burst(const std::vector<block>& blocks) {
  std::size_t most = 0;
  std::size_t before = default_pool::chunks().steps;
  for (const block& b : blocks) {
    default_pool::deallocate(b.at, b.size);
    const std::size_t now = default_pool::chunks().steps;
    most = std::max(most, now - before);
    before = now;
  }
  return most;
}

// The blocks on the running thread's free lists, counted by walking them.
std::size_t walk_lists() {
  std::size_t n = 0;
  for (std::size_t b = 0; b < detail::bucket_count; ++b)
    for (void* p = *detail::this_state()->pool.head(b); p; p = pool_detail::next_free(p))
      ++n;
  return n;
}

// A burst of `n` blocks in each order, each on a thread of its own: what it costs to free,
// at most `looks` blocks looked at in all, and what stays.
void check_bursts(std::size_t n, const std::vector<std::size_t>& sizes, std::size_t looks) {
  for (const order how :
       {order::first_in_first_out, order::last_in_first_out, order::shuffled, order::strided})
    std::thread([&] {
      std::vector<block> blocks = take_burst(n, sizes);
      arrange(blocks, how);
      const default_pool::chunk_counts peak = default_pool::chunks();
      const std::size_t most = free_burst(blocks);
      const default_pool::chunk_counts after = default_pool::chunks();
      CHECK(peak.held >= 6);
      CHECK(after.held <= 2);
      CHECK(after.steps - peak.steps <= looks);
      CHECK(most <= default_pool::max_free_steps);
      CHECK_EQ(detail::listed_blocks(*detail::this_state()), walk_lists());
    }).join();
}

} // namespace

// ------------------------------------------------------------------- the parts

TEST_CASE("burst: a chunk's count asks for a recount each count_step blocks it gets back") {
  long out = 0;
  counted a(counted_source{&out}, {.chunk_bytes = small_chunk, .aligned_chunks = true});
  std::vector<void*> blocks;
  void* p = a.allocate(16);
  const void* first = a.current_chunk();
  for (; a.current_chunk() == first; p = a.allocate(16))
    blocks.push_back(p);
  const std::size_t n = blocks.size();
  REQUIRE(n > 3 * counted::count_step);
  CHECK_EQ(counted::live_blocks<small_chunk>(blocks[0]), n);
  CHECK_EQ(counted::carved_blocks<small_chunk>(blocks[0]), n);
  std::size_t due = 0;
  for (std::size_t i = 0; i < n; ++i) {
    if (counted::count_freed<small_chunk>(blocks[i])) {
      ++due;
      CHECK_EQ(counted::recount<small_chunk>(blocks[i]), i + 1 == n);
    }
    CHECK_EQ(counted::live_blocks<small_chunk>(blocks[0]), n - i - 1);
  }
  CHECK_EQ(due, (n + counted::count_step - 1) / counted::count_step);
  // Blocks put aside and taken again: the next recount is still count_step frees away.
  for (void* q : blocks)
    counted::count_taken_again<small_chunk>(q);
  CHECK_EQ(counted::live_blocks<small_chunk>(blocks[0]), n);
  for (std::size_t i = 0; i < counted::count_step; ++i)
    CHECK_EQ(counted::count_freed<small_chunk>(blocks[i]), i + 1 == counted::count_step);
}

TEST_CASE("burst: chunks leave the carver's list from its middle, its end and its front") {
  long out = 0;
  {
    counted a(counted_source{&out}, {.chunk_bytes = small_chunk, .aligned_chunks = true});
    std::vector<std::vector<void*>> chunks; // the blocks of each, in the order they were made
    const void* current = nullptr;
    while (chunks.size() < 6) {
      void* p = a.allocate(1024);
      REQUIRE(p);
      if (a.current_chunk() != current)
        chunks.emplace_back();
      current = a.current_chunk();
      chunks.back().push_back(p);
    }
    CHECK_EQ(out, 6);
    // The newest, 5, is at the front of the list and current; 4 is made the spare.
    long left = 6;
    for (const std::size_t c : {4u, 2u, 0u, 3u, 1u}) {
      for (void* p : chunks[c])
        if (counted::count_freed<small_chunk>(p))
          CHECK(counted::recount<small_chunk>(p));
      const void* in = chunks[c][0];
      CHECK_EQ(a.keep<small_chunk>(in), c == 4);
      if (c == 4)
        continue;
      a.give_back<small_chunk>(in);
      CHECK_EQ(out, --left);
      CHECK_EQ(a.chunks(), static_cast<std::size_t>(left));
    }
  }
  CHECK_EQ(out, 0); // the destructor found the rest on the list
}

TEST_CASE("burst: parked blocks are taken by bucket, and leave with their chunk") {
  using parking = pool_detail::parking<2>;
  parking lot;
  parking::chunk_blocks a, b, c;
  void* blocks[8][2] = {};
  const auto run = [&](std::size_t from, std::size_t n) { // blocks[from..] linked, n of them
    for (std::size_t i = from; i + 1 < from + n; ++i)
      blocks[i][0] = blocks[i + 1];
  };
  CHECK(lot.take(0) == nullptr);
  run(0, 3);
  lot.park(a, 0, blocks[0], blocks[2], 3);
  lot.park(b, 0, blocks[3], blocks[3], 1);
  lot.park(b, 1, blocks[4], blocks[4], 1);
  run(5, 2);
  lot.park(c, 0, blocks[5], blocks[6], 2);
  lot.park(a, 0, blocks[7], blocks[7], 1); // onto a list that has some
  CHECK_EQ(a.count, 4u);
  CHECK_EQ(b.count, 2u);
  CHECK_EQ(lot.moved(), 8u);
  lot.drop(b); // from the middle of bucket 0's chunks, and alone in bucket 1's
  CHECK(lot.take(1) == nullptr);
  CHECK(lot.take(0) == blocks[5]); // the chunk parked last first
  CHECK(lot.take(0) == blocks[6]);
  CHECK_EQ(c.count, 0u);
  CHECK(lot.take(0) == blocks[7]);
  CHECK(lot.take(0) == blocks[0]);
  CHECK_EQ(lot.moved(), 4u);
  lot.park(c, 0, blocks[5], blocks[5], 1);
  lot.drop(a); // from the end
  CHECK(lot.take(0) == blocks[5]);
  CHECK(lot.take(0) == nullptr);
  parking::chunk_blocks d, e;
  lot.park(d, 0, blocks[0], blocks[0], 1);
  lot.park(e, 0, blocks[1], blocks[1], 1);
  lot.drop(e); // from the front, and then the one that is the front now
  lot.drop(d);
  CHECK(lot.take(0) == nullptr);
}

// ------------------------------------------------------------------- the default pool

TEST_CASE("burst: freeing n small blocks looks at about n in all, few at once, in every order") {
  check_bursts(100'000, {64}, 112'500);
}

TEST_CASE("burst: blocks of many sizes, and of few to a chunk, go back at the same cost") {
  check_bursts(20'000, {48, 200, 640, 1000, 2100, 320}, 22'500);
  // The lists stay so short that each chunk looks for its own blocks: twice as many at most.
  check_bursts(1'000, {default_pool::max_bucketed, 9000}, 2'000);
}

TEST_CASE("burst: blocks freed on another thread cost their owner no more") {
  std::thread([] {
    std::vector<block> blocks = take_burst(50'000, {64, 320});
    arrange(blocks, order::shuffled);
    const default_pool::chunk_counts peak = default_pool::chunks();
    std::thread([&blocks] { free_burst(blocks); }).join();
    CHECK_EQ(default_pool::chunks().steps, peak.steps); // all in the inbox
    CHECK_EQ(default_pool::collect(), blocks.size());
    const default_pool::chunk_counts after = default_pool::chunks();
    CHECK(after.held <= 2);
    CHECK(after.steps - peak.steps <= blocks.size() + blocks.size() / 8);
    CHECK_EQ(detail::listed_blocks(*detail::this_state()), walk_lists());
  }).join();
}

TEST_CASE("burst: what stays has one bound for every block size, burst and thread that frees") {
  // 160 and 224 bytes: more blocks to a chunk than one free parks when a chunk is empty.
  for (const std::size_t size : {std::size_t{64}, std::size_t{160}, std::size_t{224},
                                 std::size_t{640}, std::size_t{8192}, default_pool::max_bucketed})
    for (const std::size_t n : {std::size_t{4'500}, std::size_t{40'000}})
      for (const bool merged : {false, true}) {
        if (n * size > (std::size_t{64} << 20))
          continue;
        for (const order how : {order::first_in_first_out, order::shuffled})
          std::thread([&] {
            std::vector<block> blocks = take_burst(n, {size});
            arrange(blocks, how);
            if (merged) {
              std::thread([&blocks] { free_burst(blocks); }).join();
              CHECK_EQ(default_pool::collect(), n);
            } else {
              free_burst(blocks);
            }
            CHECK(default_pool::chunks().held <= (n > detail::park_from ? 3u : 6u));
          }).join();
      }
}

TEST_CASE("burst: batches of 4000 blocks freed on another thread are merged with none looked at") {
  std::thread([] {
    free_burst(take_burst(4'000, {64})); // the state may be one an earlier thread left
    const std::size_t steps = default_pool::chunks().steps;
    std::vector<block> held; // one more each round: every phase of the chunks' counts
    for (std::size_t round = 0; round < 50; ++round) {
      const std::vector<block> batch = take_burst(4'000, {64});
      std::thread([&batch] { free_burst(batch); }).join();
      CHECK_EQ(default_pool::collect(), batch.size());
      held.push_back(take_burst(1, {64}).front());
    }
    CHECK_EQ(default_pool::chunks().steps, steps);
    free_burst(held);
  }).join();
}

TEST_CASE("burst: a wave a little larger than the spare gives a chunk back and parks no other's") {
  std::thread([] {
    constexpr std::size_t size = 640;
    constexpr std::size_t fit = std::size_t{VTR_ALLOC_CPU_CHUNK_BYTES} / size;
    for (std::size_t round = 0; round < 4; ++round) // the state may be one a burst has left
      free_burst(take_burst(1'000, {size}));
    for (std::size_t round = 0; round < 10; ++round) {
      const std::vector<block> wave = take_burst(1'000, {size}); // three chunks
      const default_pool::chunk_counts peak = default_pool::chunks();
      const std::size_t moved = detail::this_state()->parked.moved();
      free_burst(wave);
      const default_pool::chunk_counts after = default_pool::chunks();
      const std::size_t given = after.given_back - peak.given_back;
      CHECK(given >= 1);
      // The blocks that left the lists are those of the chunks that went back.
      CHECK(detail::this_state()->parked.moved() - moved <= given * fit);
      CHECK_EQ(detail::listed_blocks(*detail::this_state()), walk_lists());
    }
  }).join();
}

TEST_CASE("burst: once a load grows into its parked blocks, its waves look at none again") {
  std::thread([] {
    // A block of each chunk stays, so the burst's blocks stay parked for the waves to take.
    std::vector<block> left, freed;
    for (const block& b : take_burst(20'000, {64}))
      (left.empty() || pool_chunk(left.back().at) != pool_chunk(b.at) ? left : freed).push_back(b);
    free_burst(freed);
    free_burst(take_burst(2'000, {64}));
    const std::size_t steps = default_pool::chunks().steps;
    for (std::size_t round = 0; round < 20; ++round)
      free_burst(take_burst(2'000, {64}));
    CHECK_EQ(default_pool::chunks().steps, steps);
    free_burst(left);
  }).join();
}

TEST_CASE("burst: a current chunk with all its blocks parked goes back when the carver moves on") {
  std::thread([] {
    // Four chunks opened (the thread's state may be one an earlier case's thread left, its
    // chunk partly carved) and the fourth filled to its end: still current.
    constexpr std::size_t size = 512;
    constexpr std::size_t fit = std::size_t{VTR_ALLOC_CPU_CHUNK_BYTES} / size -
                                (detail::cpu_carver::header_bytes + size - 1) / size;
    std::vector<block> blocks = take_burst(1, {size});
    const auto state = [] { return detail::this_state(); };
    const void* bump = state()->carver.current_chunk();
    for (std::size_t opened = 0; opened < 4;) {
      blocks.push_back(take_burst(1, {size}).front());
      opened += state()->carver.current_chunk() != bump;
      bump = state()->carver.current_chunk();
    }
    const std::vector<block> more = take_burst(fit - 1, {size});
    blocks.insert(blocks.end(), more.begin(), more.end());
    // The current chunk's blocks first: the chunks that empty after it park them all.
    arrange(blocks, order::last_in_first_out);
    free_burst(blocks);
    const auto& last = detail::cpu_carver::extra<VTR_ALLOC_CPU_CHUNK_BYTES>(bump);
    REQUIRE(state()->carver.current_chunk() == bump);
    REQUIRE(last.count == fit);
    REQUIRE(detail::cpu_carver::carved_blocks<VTR_ALLOC_CPU_CHUNK_BYTES>(bump) == fit);
    const default_pool::chunk_counts before = default_pool::chunks();
    void* other = default_pool::allocate(4096); // does not fit what is left of it
    CHECK(pool_chunk(other) != pool_chunk(bump));
    CHECK_EQ(default_pool::chunks().given_back, before.given_back + 1);
    CHECK_EQ(default_pool::chunks().held, before.held);
    default_pool::deallocate(other, 4096);
  }).join();
}

TEST_CASE("burst: a load that goes up and down by 400 blocks looks at none") {
  std::thread([] {
    // Every phase of the chunks' counts: the level rises by one block a round.
    std::vector<block> held = take_burst(6'000, {64, 320, 640});
    const std::size_t steps = default_pool::chunks().steps;
    for (std::size_t round = 0; round < 300; ++round) {
      const std::vector<block> wave = take_burst(400, {64, 320, 640});
      free_burst(wave);
      held.push_back(take_burst(1, {64}).front());
    }
    CHECK_EQ(default_pool::chunks().steps, steps);
    free_burst(held);
  }).join();
}

TEST_CASE("burst: a block left in each chunk holds it, and the parked blocks are used again") {
  std::thread([] {
    constexpr std::size_t n = 50'000;
    std::vector<block> blocks = take_burst(n, {64});
    std::vector<block> left, freed;
    for (const block& b : blocks)
      (left.empty() || pool_chunk(left.back().at) != pool_chunk(b.at) ? left : freed).push_back(b);
    const default_pool::chunk_counts peak = default_pool::chunks();
    arrange(freed, order::shuffled);
    free_burst(freed);
    CHECK_EQ(default_pool::chunks().held, peak.held);
    const std::uint64_t carved = default_pool::stats().carved;
    // The same load again: no chunk more, no block carved, and no block handed out twice.
    std::vector<block> again = take_burst(freed.size(), {64});
    CHECK_EQ(default_pool::chunks().held, peak.held);
    CHECK_EQ(default_pool::stats().carved, carved);
    again.insert(again.end(), left.begin(), left.end());
    for (std::size_t i = 0; i < again.size(); ++i)
      std::memcpy(again[i].at, &i, sizeof i);
    std::size_t wrong = 0;
    for (std::size_t i = 0; i < again.size(); ++i)
      wrong += std::memcmp(again[i].at, &i, sizeof i) != 0;
    CHECK_EQ(wrong, 0u);
    arrange(again, order::shuffled);
    free_burst(again);
    CHECK(default_pool::chunks().held <= 2);
  }).join();
}

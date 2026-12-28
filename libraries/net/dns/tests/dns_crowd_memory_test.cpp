// Many lookups of one name through one machine_resolver when there is no memory for a coroutine's
// frame, whichever it is: the lookup's own, or that of the question that all of them share. This
// program's pages come from the test, which can refuse them.
#include "crowd.hpp"

#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/allocators/testing/refusing_pages.hpp>

using namespace crowds;

// The page heap keeps its chunks for the next program, and at the end only its free pages, which
// AddressSanitizer has poisoned, may point to one: that is no leak. No other build calls it.
extern "C" const char* __lsan_default_options(); // NOLINT(bugprone-reserved-identifier)
extern "C" const char* __lsan_default_options() { return "use_poisoned=1"; } // NOLINT

namespace {
// Until it goes there are no pages, and in the pool no block of `size` bytes.
class little_memory {
  static constexpr std::size_t page = 4096;

public:
  explicit little_memory(std::size_t size) : size_(size) {
    alloc::testing::no_more_pages = true;
    take(pages_, [] { return alloc::pages::allocate(page); });
    take(blocks_, [size] { return alloc::default_pool::allocate(size); });
  }
  ~little_memory() {
    alloc::testing::no_more_pages = false;
    for (void* const one : blocks_)
      alloc::default_pool::deallocate(one, size_);
    for (void* const one : pages_)
      alloc::pages::deallocate(one, page);
  }
  little_memory(const little_memory&) = delete;
  little_memory& operator=(const little_memory&) = delete;

private:
  static void take(std::vector<void*>& all, auto next) {
    while (void* const one = next()) {
      REQUIRE(all.size() < 100'000);
      all.push_back(one);
    }
  }
  std::size_t size_;
  std::vector<void*> pages_, blocks_;
};

// Its own frame is there before the memory goes: it looks the name up once `begin` is requested.
task<void> look_after(crowd& on, io::cancel_token begin, std::size_t at) {
  co_await io::pause_until(on.bench.loop, instant::max(), begin);
  const instant from = on.bench.loop.now();
  ending end;
  try {
    const auto got = co_await on.names.resolve("www.test", dns::family::ipv4);
    end.code = got.code;
  } catch (const out_of_space&) {
    end.threw = true;
  }
  end.took = on.bench.loop.now() - from;
  on.ends[at] = end;
}
} // namespace

TEST_CASE("dns crowd: a frame refused, whichever it is, ends lookups of one name with an exception "
          "at once, and leaves nothing; the next ones are answered") {
  std::size_t none_refused = 0, all_refused = 0;
  for (std::size_t size = 128; size <= 4096; size += 128) {
    crowd in(12);
    in.run([](crowd& on, std::size_t missing) -> task<void> {
      // The pool keeps the blocks of these, so that it lacks those of one size alone.
      for (int i = 0; i < 5; ++i)
        on.start(std::format("before{}.test", i));
      (void)co_await on.bench.loop.sleep_for(seconds(1));
      on.ends.assign(5, {});
      io::cancel_source begin;
      for (std::size_t i = 0; i < 5; ++i)
        on.bench.loop.spawn(look_after(on, begin.token(), i));
      co_await on.bench.loop.yield();
      {
        const little_memory now(missing);
        begin.request_cancel();
        for (int i = 0; i < 5; ++i) // with what the first pass woke
          co_await on.bench.loop.yield();
      }
      (void)co_await on.bench.loop.sleep_for(seconds(1));
      CHECK_EQ(on.sockets.open_now, 0u);
      on.start("www.test");
      (void)co_await on.bench.loop.sleep_for(seconds(1));
    }(in, size));
    std::size_t threw = 0;
    for (const ending& each : in.ends) {
      threw += each.threw ? 1u : 0u;
      // Whoever was not refused has the answer, or was told that this machine is short of memory.
      CHECK(each.threw || each.code == status::ok || each.code == status::no_resources);
      if (each.threw)
        CHECK(each.took == duration{});
    }
    CHECK(in.ends.back().code == status::ok);
    none_refused += threw == 0 ? 1u : 0u;
    all_refused += threw == 5 ? 1u : 0u;
  }
  CHECK(none_refused > 0);
  CHECK(all_refused > 0);
}

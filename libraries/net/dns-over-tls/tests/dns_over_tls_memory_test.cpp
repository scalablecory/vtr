// A question over kept connections when there is no memory for the connection, for one of its
// coroutines' frames or for what the opener needs. This program's pages come from the test, which
// can refuse them.
#include "name_servers.hpp"

#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/allocators/testing/refusing_pages.hpp>

using namespace name_servers;

// As in dns_crowd_memory_test.cpp of dns: chunks that the page heap keeps are no leak.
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

// How the questions ended for which there was little memory.
struct counts {
  unsigned refused = 0, short_here = 0, made = 0;
};
task<void> live_without(lab& in, std::size_t missing, counts& out) {
  // A whole life first, so that the pool has a block of every size that is needed.
  CHECK((co_await in.ask("before.example")).found());
  co_await in.sleep(seconds(11));
  REQUIRE(in.first.open == 0);
  dns::name host;
  REQUIRE(host.assign("www.example"));
  {
    std::optional<lab::lines_type::question> one;
    {
      const little_memory now(missing);
      one.emplace(in.lines, in.first.at(), host, dns::type_a);
    }
    if (one->is_over()) {
      CHECK(one->answer() == nullptr);
      ++out.refused;
      out.short_here += one->ran_short();
      const dns::unreachable* const why = in.lines.trouble();
      CHECK(one->ran_short() || (why != nullptr && why->code == errc::no_space));
    } else {
      ++out.made;
    }
    co_await in.sleep(milliseconds(1100));
  }
  CHECK((co_await in.ask("after.example")).found());
}
} // namespace

TEST_CASE("dns kept: without memory for a connection, whichever part of it, a question fails at "
          "once, and later ones are answered") {
  counts all;
  for (std::size_t size = 128; size <= 8192; size += 128) {
    lab here;
    here.run(live_without(here, size, all));
  }
  CHECK(all.refused >= 2); // the connection itself, and a frame
  CHECK(all.short_here >= 1);
  CHECK(all.made >= 1); // sizes that nobody needs
}

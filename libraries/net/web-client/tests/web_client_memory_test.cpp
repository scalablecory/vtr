// web::client when the machine runs out of memory or sockets at any step: it says so at once,
// and the next request works. This program's pages come from the test, which can refuse them.
#include "plain_sockets.hpp"
#include <chrono>
#include <new>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/allocators/pool.hpp>
#include <vtr/allocators/testing/refusing_pages.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;
using namespace fixture;

namespace {

// Until it goes there are no pages, and in the pool no block of `size` bytes. It still has those
// of other sizes that it had.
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

task<std::string> get(auto& web, std::string_view address) {
  try {
    auto page = co_await web.get(address, {.within = time::seconds(5)});
    const std::string_view text = co_await page.text();
    co_return std::string(text);
  } catch (const vtr::failure& e) {
    if (e.is(web::error::no_memory))
      co_return "no memory";
    co_return e.is(vtr::errc::no_space) ? "no memory to start" : e.what();
  } catch (const std::bad_alloc&) {
    co_return "bad_alloc";
  }
}

} // namespace

TEST_CASE("web client: no memory at any step is told at once, and the next request works") {
  const plain_server server;
  int refused = 0, answered = 0;
  const auto start = std::chrono::steady_clock::now();
  net::run([&](auto& net) {
    return [](auto& on, std::string_view address, int& no, int& yes) -> task<void> {
      web::client web(on);
      for (std::size_t size = 32; size <= 16384; size += size / 8) {
        // Its frame, which is this test's own, is taken before the request that leaves in the
        // pool what one takes: after it, the frame could take one of those blocks.
        auto work = get(web, address);
        const std::string before = co_await get(web, address);
        CHECK_EQ(before, "hello");
        std::string end;
        {
          const little_memory rest(size);
          end = co_await std::move(work);
        }
        yes += end == "hello" ? 1 : 0;
        no += end == "no memory" ? 1 : 0;
        CHECK(end == "hello" || end == "no memory" || end == "no memory to start");
      }
    }(net, server.address, refused, answered);
  });
  CHECK(refused >= 3); // it was short of memory in more than one place
  CHECK(answered >= 1);
  CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
}

TEST_CASE("web client: no socket left is told at once, and the next request works") {
  const plain_server server;
  net::run([&](auto& net) {
    return [](auto& on, std::string_view address) -> task<void> {
      web::client web(on);
      CHECK_EQ(co_await get(web, address), "hello");
      std::string end;
      {
        const all_descriptors none;
        end = co_await get(web, address);
      }
      CHECK_EQ(end, "no memory");
      CHECK_EQ(co_await get(web, address), "hello");
    }(net, server.address);
  });
}

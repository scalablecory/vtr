// tls::connect when the machine has no memory left: it says so at once, and what it had taken
// is there again. This program's pages come from the test, which can refuse them.
#include "fixture.hpp"
#include <cstdlib>
#include <vtr/allocators/pages.hpp>
#include <vtr/net/run.hpp>
#include <vtr/testing/testing.hpp>

using namespace fixture;

namespace {
bool refuses = false;
}

namespace vtr::alloc {
void* take_system_chunks(std::size_t bytes, std::size_t align) noexcept {
  return refuses ? nullptr : std::aligned_alloc(align, bytes);
}
void give_system_chunks(void* chunks, std::size_t) noexcept { std::free(chunks); }
} // namespace vtr::alloc

namespace {

// Every block of a secure connection's size that is left, until it goes.
class all_pages {
public:
  all_pages() {
    refuses = true;
    while (void* const one = alloc::pages::allocate(secure::memory)) {
      REQUIRE(taken_.size() < 10'000);
      taken_.push_back(one);
    }
  }
  ~all_pages() {
    refuses = false;
    for (void* const one : taken_)
      alloc::pages::deallocate(one, secure::memory);
  }
  all_pages(const all_pages&) = delete;
  all_pages& operator=(const all_pages&) = delete;

private:
  std::vector<void*> taken_;
};

task<std::string> try_it(net::system_network& net, tls::connect_options options, bool memory) {
  auto door = net.listen({loopback, 0});
  auto to = co_await net.connect({loopback, door.local_endpoint().port()});
  std::optional<all_pages> none;
  if (!memory)
    none.emplace();
  options.within = time::milliseconds(20);
  try {
    (void)co_await tls::over(net, std::move(*to), "server.test", options);
  } catch (const vtr::failure& e) {
    co_return told(e);
  }
  co_return "secure";
}

} // namespace

TEST_CASE("tls connect: no memory for a connection is told at once") {
  credentials theirs;
  const auto with = [&](bool memory) {
    return net::run([&](auto& net) { return try_it(net, theirs.options(), memory); });
  };
  for (int again = 0; again < 3; ++again) {
    CHECK_EQ(with(false), "out_of_space: there is no memory left for a secure connection");
    CHECK_EQ(with(true), "connection_failure: there was no secure connection in time");
  }
}

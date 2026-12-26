// tls::connect when the machine has no memory left: it says so at once, and what it had taken
// is there again, wiped. This program's pages come from the test, which can refuse them.
#include "fixture.hpp"
#include <algorithm>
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

// How many bytes of a block are not zero, before its end and after it.
task<std::pair<std::size_t, std::size_t>> left_behind(net::system_network& net) {
  using block = tls::detail::secure_block<uring::tcp6_stream>;
  credentials theirs;
  auto door = net.listen({loopback, 0});
  auto to = co_await net.connect({loopback, door.local_endpoint().port()});
  auto chance = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(net.entropy())});
  REQUIRE(chance.has_value());
  auto* const room = static_cast<std::byte*>(alloc::pages::allocate(sizeof(block), alignof(block)));
  std::fill_n(room, sizeof(block), std::byte{0x5a}); // as if records had filled its buffers
  const auto not_zero = [&] {
    return static_cast<std::size_t>(
        std::count_if(room, room + sizeof(block), [](std::byte b) { return b != std::byte{0}; }));
  };
  auto* const one = ::new (room) block(net.loop(), std::move(*chance), tls::clock_ref(theirs.clock),
                                       theirs.authorities(), std::move(*to), "server.test", {});
  const std::size_t before = not_zero();
  block::destroy(one);
  const std::size_t after = not_zero();
  alloc::pages::deallocate(room, sizeof(block), alignof(block));
  co_return std::pair(before, after);
}

} // namespace

TEST_CASE("tls connect: a connection leaves nothing of what passed through it") {
  const auto [before, after] = net::run([](auto& net) { return left_behind(net); });
  CHECK(before > 50'000);
  CHECK_EQ(after, std::size_t{0});
}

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

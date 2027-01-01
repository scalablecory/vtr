// What becomes of a secure connection's pages at its end: when they go back, and what they hold.
#include "fixture.hpp"
#include <algorithm>
#include <vtr/allocators/pages.hpp>
#include <vtr/io/testing/keeping_stream.hpp>
#include <vtr/net/run.hpp>
#include <vtr/testing/testing.hpp>

using namespace fixture;

namespace {

// How many bytes of a connection's pages are not zero, before its end and after it, but
// for the owner in front and the padding behind, where nothing of it ever is.
task<std::pair<std::size_t, std::size_t>> left_behind(net::system_network& net) {
  using block = tls::detail::secure_block<stream_type>;
  using pages = typename block::pages;
  constexpr std::size_t front = sizeof(tls::input_owner), behind = alignof(pages);
  credentials theirs;
  auto door = net.listen({loopback, 0});
  auto to = co_await net.connect({loopback, door.local_endpoint().port()});
  auto chance = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(net.entropy())});
  REQUIRE(chance.has_value());
  void* const pin = alloc::pages::allocate(alloc::pages::page_size()); // its chunk stays
  auto* const room = static_cast<std::byte*>(alloc::pages::allocate(sizeof(pages), alignof(pages)));
  std::fill_n(room, sizeof(pages), std::byte{0x5a}); // as if records had filled its buffers
  alloc::pages::deallocate(room, sizeof(pages), alignof(pages));
  const auto not_zero = [&] {
    return static_cast<std::size_t>(std::count_if(room + front, room + sizeof(pages) - behind,
                                                  [](std::byte b) { return b != std::byte{0}; }));
  };
  const tls::detail::remembering_authenticator checks(theirs.authorities());
  auto* const one = pages::make(net.loop(), std::move(*chance), tls::clock_ref(theirs.clock),
                                checks, std::move(*to), "server.test",
                                std::span<const std::string_view>{}, crypto::cpu_features{});
  REQUIRE(static_cast<void*>(one) == room); // the same pages
  const std::size_t before = not_zero();
  block::free(&one->inside());
  const std::size_t after = not_zero();
  alloc::pages::deallocate(pin, alloc::pages::page_size());
  co_return std::pair(before, after);
}

// A handshake that is destroyed while the system reads for it. Whether another connection could
// have its pages while the system still had that read, and afterwards.
task<std::pair<bool, bool>> given_up(net::system_network& net) {
  using stream = io::testing::keeping_stream;
  constexpr std::size_t size = tls::secure_stream<stream>::memory;
  const auto free_block = [] {
    void* const one = alloc::pages::allocate(size);
    alloc::pages::deallocate(one, size);
    return one;
  };
  credentials theirs;
  io::testing::keeping_wire on;
  void* const pin = alloc::pages::allocate(alloc::pages::page_size()); // its chunk stays
  void* const before = free_block();
  {
    auto shaking = tls::over(net, stream(on), "server.test", theirs.options());
    shaking.handle().resume();
    for (int turn = 0; turn < 100 && !on.reading; ++turn)
      (void)co_await net.loop().sleep_for(time::milliseconds(1));
    REQUIRE(on.reading);
  }
  for (int turn = 0; turn < 20; ++turn) // the block's own end
    (void)co_await net.loop().sleep_for(time::milliseconds(1));
  REQUIRE(!on.kept.empty());
  const bool while_read = free_block() == before;
  on.kept.reset();
  const bool afterwards = free_block() == before;
  alloc::pages::deallocate(pin, alloc::pages::page_size());
  co_return std::pair(while_read, afterwards);
}

} // namespace

TEST_CASE("tls connect: a connection that is given up keeps its pages while the system reads") {
  const auto [while_read, afterwards] = net::run([](auto& net) { return given_up(net); });
  CHECK(!while_read);
  CHECK(afterwards);
}

TEST_CASE("tls connect: a connection leaves nothing of what passed through it") {
  const auto [before, after] = net::run([](auto& net) { return left_behind(net); });
  CHECK(before > 50'000);
  CHECK_EQ(after, std::size_t{0});
}

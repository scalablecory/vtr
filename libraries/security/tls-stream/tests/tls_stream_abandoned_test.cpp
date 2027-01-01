// A stream that goes while the system still has a read of its transport, as io_uring and IOCP may
// (io/concepts.hpp: "Destroying a suspended awaiter abandons the operation"): with an owner, `in`
// stays until that read is over, and only it. Over a stream that keeps an abandoned read's lease
// until the test gives it back.
#include "rig.hpp"
#include <algorithm>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/allocators/pages.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/testing/keeping_stream.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls_stream/stream_pages.hpp>

using namespace vtr;
using io::testing::keeping_stream;
using io::testing::keeping_wire;

namespace {

// The server's end of a connection, in pages.
class line {
public:
  line(tls::input_owner& owner, std::span<std::byte> in, rig::credentials& keys,
       keeping_stream below)
      : config_(keys.server_config()), conn_(config_, messages_),
        state_(conn_, std::move(below), {.in = in, .out = out_, .plain = plain_, .owner = &owner}) {
    std::ranges::fill(secret, std::byte{0x5a});
  }
  auto& state() noexcept { return state_; }
  std::byte secret[64];

private:
  tls::server_config<rig::provider, rig::signer> config_;
  std::byte out_[2 * tls::max_record], plain_[4096], messages_[16384];
  rig::server_t conn_;
  tls::stream_state<rig::server_t, keeping_stream> state_;
};
using pages = tls::stream_pages<line>;

// Whether the block at `one` can be had again. The page heap gives the lowest that fits; under a
// sanitizer, whose allocator stands in, each answer is right.
bool is_free(const void* one) {
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
  (void)one;
  return true;
#else
#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
  return one != nullptr;
#endif
#endif
  void* const again = alloc::pages::allocate(sizeof(pages), alignof(pages));
  alloc::pages::deallocate(again, sizeof(pages), alignof(pages));
  return again == one;
#endif
}

struct world {
  // Keeps the heap's chunk, so that a block that went back is found in the same place.
  void* const pin = alloc::pages::allocate(alloc::pages::page_size());
  rig::credentials keys;
  keeping_wire on;
  io::cancel_source stop;
  pages* const block = pages::make(keys, keeping_stream(on));
  std::optional<task<bool>> shaking;

  static task<bool> shakes(line& with, io::cancel_token until) {
    co_return co_await with.state().handshake(until);
  }
  void begin() {
    shaking.emplace(shakes(block->inside(), stop.token()));
    shaking->handle().resume();
    REQUIRE(on.reading);
  }
  ~world() { alloc::pages::deallocate(pin, alloc::pages::page_size()); }
};

} // namespace

TEST_CASE("tls stream: a transport read that outlives the stream keeps `in`, and nothing else") {
  world at;
  REQUIRE(at.block != nullptr);
  at.begin();
  at.shaking.reset(); // gives the read up
  REQUIRE(!at.on.kept.empty());
  const line* const inside = &at.block->inside();
  const std::span<const std::byte> all(reinterpret_cast<const std::byte*>(inside), sizeof(line));
  CHECK(std::ranges::count(inside->secret, std::byte{0x5a}) == 64);
  pages::free(at.block);
  // What the stream had is wiped now, and the memory is still nobody else's.
  CHECK(std::ranges::count(all, std::byte{0}) == std::ptrdiff_t{sizeof(line)});
#if !defined(__SANITIZE_ADDRESS__)
  void* const other = alloc::pages::allocate(sizeof(pages), alignof(pages));
  CHECK(other != at.block);
  alloc::pages::deallocate(other, sizeof(pages), alignof(pages));
#endif
  const std::span<std::byte> room = at.on.kept.spare();
  CHECK_EQ(room.size(), tls::max_record);
  std::memset(room.data(), 0xee, room.size()); // on linux-asan: it is memory still
  at.on.kept.reset();
  CHECK(is_free(at.block));
}

TEST_CASE("tls stream: pages go at once when no read has them") {
  {
    world unused;
    REQUIRE(unused.block != nullptr);
    pages::free(unused.block);
    CHECK(is_free(unused.block));
  }
  world at;
  REQUIRE(at.block != nullptr);
  at.begin();
  at.stop.request_cancel(); // the read ends, and whoever waits for it is told
  REQUIRE(at.on.poll());
  REQUIRE(at.shaking->handle().done());
  CHECK(at.on.kept.empty());
  at.shaking.reset();
  pages::free(at.block);
  CHECK(is_free(at.block));
}

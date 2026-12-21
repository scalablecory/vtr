// Bounded ordinary SEND arithmetic and scripted terminal events on real ring/socket state.
#include "../src/exchange_state.hpp"
#include <vtr/testing/testing.hpp>

#include <array>
#include <cerrno>
#include <limits>
#include <sys/socket.h>
#include <unistd.h>

using namespace vtr;

namespace {
// Small writes whose result can be inspected without an awaiting coroutine.
struct pending_write : io::lent_write {
  explicit pending_write(std::span<const std::byte> bytes)
      : lent_write(bytes, io::write_option::none, {}) {}
  io::error result() noexcept { return resumed(); }
};

// The state and socket remain valid even when a broken completion handler resubmits.
struct event_fixture {
  // Callback redirection survives any test assertion until destructor cleanup ends.
  struct terminal_script {
    void (*original)(void*, std::int64_t) noexcept = nullptr;
    void* context = nullptr;
  } script;
  uring::sized_ring<> ring;
  uring::detail::exchange_state state;
  const std::array<std::byte, 3> bytes{};
  pending_write first;
  pending_write second;
  int peer = -1;
  explicit event_fixture(bool empty_follower = false)
      : first(bytes), second(empty_follower ? std::span<const std::byte>{} : bytes) {
    VTR_ASSERT(ring.init().has_value());
    int sockets[2];
    VTR_ASSERT(::socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    state.owner = &ring;
    state.fd = sockets[0];
    peer = sockets[1];
  }
  ~event_fixture() {
    uring::detail::close_exchange(&state, false);
    const auto end = uring::monotonic_clock{}.now() + time::seconds(2);
    while (ring.table().in_use() != 0) {
      VTR_ASSERT(uring::monotonic_clock{}.now() < end);
      ring.wait(uring::monotonic_clock{}.now() + time::milliseconds(1));
    }
    ::close(peer);
  }
};
} // namespace

TEST_CASE("uring exchange: send length stays positive and signed representable") {
  using uring::detail::exchange_send_length;
  CHECK_EQ(exchange_send_length(0), 0U);
  CHECK_EQ(exchange_send_length(1), 1U);
  CHECK_EQ(exchange_send_length(2147483646), 2147483646U);
  CHECK_EQ(exchange_send_length(2147483647), 2147483647U);
  CHECK_EQ(exchange_send_length(2147483648ULL), 2147483647U);
  if constexpr (sizeof(std::size_t) > 4) {
    CHECK_EQ(exchange_send_length(4294967296ULL), 2147483647U);
    CHECK_EQ(exchange_send_length(std::numeric_limits<std::size_t>::max()), 2147483647U);
  }
}

TEST_CASE("uring exchange: zero send ends the current write and queued followers") {
  event_fixture f;
  auto& first = f.first;
  auto& second = f.second;
  f.state.writes.push_back(first);
  f.state.writes.push_back(second);
  uring::detail::complete_exchange_send(f.state, 0);
  CHECK(!first.pending());
  CHECK(!second.pending());
  CHECK_EQ(f.state.stats.sends, 0U);
  CHECK(f.state.send_slot == nullptr);
  if (!first.pending())
    CHECK(first.result() == io::error::io_failure);
  if (!second.pending())
    CHECK(second.result() == io::error::io_failure);
}

TEST_CASE("uring exchange: failed send preserves the native error for followers") {
  event_fixture f;
  auto& first = f.first;
  auto& second = f.second;
  f.state.writes.push_back(first);
  f.state.writes.push_back(second);
  uring::detail::complete_exchange_send(f.state, -ECONNRESET);
  REQUIRE(!first.pending());
  REQUIRE(!second.pending());
  CHECK(first.result() == io::error::connection_reset);
  CHECK(second.result() == io::error::connection_reset);
  CHECK_EQ(f.state.stats.sends, 0U);
}

TEST_CASE("uring exchange: canceled send keeps the queued empty write usable") {
  event_fixture f(true);
  auto& first = f.first;
  auto& second = f.second;
  first.stream_word = 1;
  f.state.writes.push_back(first);
  f.state.writes.push_back(second);
  uring::detail::complete_exchange_send(f.state, -ECANCELED);
  REQUIRE(!first.pending());
  REQUIRE(!second.pending());
  CHECK(first.result() == io::error::canceled);
  CHECK(second.result() == io::error{});
  CHECK_EQ(f.state.stats.sends, 0U);
}

TEST_CASE("uring exchange: partial positive send followed by zero ends without resubmitting") {
  event_fixture f;
  f.state.writes.push_back(f.first);
  f.state.writes.push_back(f.second);
  uring::detail::complete_exchange_send(f.state, 1);
  REQUIRE(f.state.send_slot != nullptr);
  CHECK_EQ(f.first.taken, 1U);
  CHECK_EQ(f.state.stats.sends, 1U);
  // The posted remainder uses a real slot/socket. Script only its terminal result,
  // preserving the original callback and its event lifetime wrapper.
  auto& script = f.script;
  script.original = f.state.send_slot->payload.on_terminal;
  script.context = f.state.send_slot->payload.ctx;
  f.state.send_slot->payload.ctx = &script;
  f.state.send_slot->payload.on_terminal = [](void* context, std::int64_t) noexcept {
    auto& event = *static_cast<event_fixture::terminal_script*>(context);
    event.original(event.context, 0);
  };
  const auto end = uring::monotonic_clock{}.now() + time::seconds(2);
  while (f.state.send_slot != nullptr) {
    REQUIRE(uring::monotonic_clock{}.now() < end);
    f.ring.wait(uring::monotonic_clock{}.now() + time::milliseconds(1));
  }
  REQUIRE(!f.first.pending());
  REQUIRE(!f.second.pending());
  CHECK(f.first.result() == io::error::io_failure);
  CHECK(f.second.result() == io::error::io_failure);
  CHECK_EQ(f.first.taken, 1U);
  CHECK_EQ(f.state.stats.sends, 1U);
}

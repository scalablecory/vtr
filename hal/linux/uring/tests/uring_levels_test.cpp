// When the ring tells the kernel of a write, and by how many system calls: eight connections
// that write in one turn share the poll's call at io::write, and each has its own, before the
// write returns, at io::flush. The peers are the other ends of socket pairs, so what the
// kernel was given shows there in the same moment.
#include <vtr/coro/detached.hpp>
#include <vtr/io/gather.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/buffer_ring.hpp>
#include <vtr/uring/exchange.hpp>
#include <vtr/uring/net.hpp>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

using namespace vtr;

namespace {
constexpr std::size_t connections = 8;
constexpr std::string_view word = "hello";

std::span<const std::byte> bytes_of(std::string_view chars) {
  return std::as_bytes(std::span(chars));
}

// A stream's end of a socket pair, and the peer's, which only looks at what came.
struct line {
  explicit line(uring::ring& r) {
    std::array<int, 2> ends{};
    VTR_ASSERT(::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends.data()) == 0);
    ours = uring::tcp_stream(r, ends[0]);
    peer = ends[1];
  }
  line(const line&) = delete;
  line& operator=(const line&) = delete;
  ~line() { ::close(peer); }
  [[nodiscard]] std::size_t came() const {
    int waiting = 0;
    VTR_ASSERT(::ioctl(peer, FIONREAD, &waiting) == 0);
    return static_cast<std::size_t>(waiting);
  }
  uring::tcp_stream ours;
  int peer = -1;
};

enum class form { plain, owned, gathered };

task<void> say(uring::tcp_stream& s, buffer_pool& pool, form how, io::write_mode mode, int* out) {
  auto text = pool.try_acquire();
  if (how == form::gathered) {
    VTR_ASSERT(io::gather::begin(text) && io::gather::add_copy(text, bytes_of(word)));
    const auto sent = co_await s.write_gather(std::move(text), {}, mode);
    *out += sent.status == word.size() ? 1 : 0;
    co_return;
  }
  std::memcpy(text.append(word.size()).data(), word.data(), word.size());
  if (how == form::owned) {
    const auto sent = co_await s.write_owned(std::move(text), {}, mode);
    *out += sent.status == word.size() ? 1 : 0;
  } else {
    const auto sent = co_await s.write(std::move(text), {}, mode);
    *out += sent.status == word.size() ? 1 : 0;
  }
}

task<void> lend(uring::tcp_exchange_stream& s, std::string_view chars, io::write_mode mode,
                int* out) {
  const auto sent = co_await s.write(bytes_of(chars), mode);
  *out += sent.has_value() ? 1 : 0;
}

// Runs the ring until `done`; false after some seconds.
template <class Done>
bool pump(uring::ring& r, Done done) {
  for (int i = 0; i < 500 && !done(); ++i)
    r.wait(uring::monotonic_clock{}.now() + time::milliseconds(10));
  return done();
}

// Refuses the first `times` calls that submit, as a kernel without room does.
struct no_room {
  int times;
  static int hook(void* ctx, unsigned to_submit, unsigned) noexcept {
    auto* self = static_cast<no_room*>(ctx);
    if (to_submit == 0 || self->times == 0)
      return uring::ring::enter_passthrough;
    --self->times;
    return -EBUSY;
  }
};
} // namespace

TEST_CASE("uring: eight connections that write in one turn take one system call, and a flush "
          "takes its own before it returns") {
  for (const form how : {form::plain, form::owned, form::gathered}) {
    for (const io::write_level level : {io::more, io::write, io::flush}) {
      for (const bool ends : {false, true}) {
        uring::ring r;
        REQUIRE(r.init().has_value());
        fixed_buffer_pool<2048, connections> pool;
        std::array<std::optional<line>, connections> lines;
        int sent = 0;
        const bool now = level == io::flush;
        const io::write_mode mode = ends ? level | io::end : io::write_mode(level);
        for (std::size_t i = 0; i < connections; ++i) {
          lines[i].emplace(r);
          const std::uint64_t before = r.stats().enters;
          start_detached(say(lines[i]->ours, pool, how, mode, &sent));
          CHECK_EQ(r.stats().enters - before, now ? 1u : 0u);
          CHECK_EQ(lines[i]->came(), now ? word.size() : 0u);
        }
        CHECK_EQ(sent, 0); // no writer runs on inside another's call
        const std::uint64_t before = r.stats().enters;
        r.flush(); // the poll's
        CHECK_EQ(r.stats().enters - before, now ? 0u : 1u);
        for (const auto& each : lines)
          CHECK_EQ(each->came(), word.size());
        CHECK(pump(r, [&] { return sent == static_cast<int>(connections); }));
      }
    }
  }
}

TEST_CASE("uring: a flush takes along what other connections wrote before it") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 2> pool;
  line first(r), second(r);
  int sent = 0;
  start_detached(say(first.ours, pool, form::plain, io::write, &sent));
  CHECK_EQ(first.came(), 0u);
  start_detached(say(second.ours, pool, form::plain, io::flush, &sent));
  CHECK_EQ(first.came(), word.size());
  CHECK_EQ(second.came(), word.size());
  CHECK_EQ(r.stats().enters, 1u);
  CHECK(pump(r, [&] { return sent == 2; }));
}

namespace {
task<void> flush_nothing(uring::tcp_stream& s, form how, int* out) {
  if (how == form::owned) {
    const auto sent = co_await s.write_owned({}, {}, io::flush);
    *out += sent.status == 0u ? 1 : 0;
  } else {
    const auto sent = co_await s.write({}, {}, io::flush);
    *out += sent.status == 0u ? 1 : 0;
  }
}
} // namespace

TEST_CASE("uring: a flush of no bytes ends in the call, without the kernel") {
  for (const form how : {form::plain, form::owned}) {
    uring::ring r;
    REQUIRE(r.init().has_value());
    fixed_buffer_pool<2048, 1> pool;
    line one(r);
    int sent = 0;
    start_detached(say(one.ours, pool, form::plain, io::write, &sent));
    REQUIRE(pump(r, [&] { return sent == 1; })); // what went before is with the kernel
    const std::uint64_t before = r.stats().enters;
    start_detached(flush_nothing(one.ours, how, &sent));
    CHECK_EQ(sent, 2);
    r.flush(); // nothing was queued either
    CHECK_EQ(r.stats().enters, before);
    CHECK_EQ(r.table().in_use(), 0u);
  }
}

TEST_CASE("uring: a flush that the kernel has no room for goes with the next poll") {
  uring::ring r;
  REQUIRE(r.init().has_value());
  fixed_buffer_pool<2048, 1> pool;
  line one(r);
  int sent = 0;
  no_room refusal{1};
  r.set_enter_hook(&no_room::hook, &refusal);
  start_detached(say(one.ours, pool, form::plain, io::flush, &sent));
  CHECK_EQ(one.came(), 0u);
  CHECK_EQ(sent, 0); // it waits, and does not fail
  CHECK_EQ(r.stats().submits_deferred, 1u);
  r.poll();
  CHECK_EQ(one.came(), word.size());
  r.set_enter_hook(nullptr, nullptr);
  CHECK(pump(r, [&] { return sent == 1; }));
}

TEST_CASE("uring exchange: a flush is with the kernel before it returns, one of no bytes takes "
          "the write before it along, and one behind a send goes when that was taken") {
  uring::ring ring;
  REQUIRE(ring.init().has_value());
  fixed_buffer_pool<2048, 8> pool;
  {
    uring::buffer_ring buffers(ring, pool, {.entries = 4});
    line usual(ring), flushed(ring), promised(ring);
    uring::tcp_exchange_stream writes(std::move(usual.ours), buffers);
    uring::tcp_exchange_stream flushes(std::move(flushed.ours), buffers);
    uring::tcp_exchange_stream promises(std::move(promised.ours), buffers);
    int sent = 0;
    start_detached(lend(writes, word, io::write, &sent));
    CHECK_EQ(usual.came(), 0u);
    start_detached(lend(flushes, word, io::flush, &sent));
    CHECK_EQ(flushed.came(), word.size());
    CHECK_EQ(usual.came(), word.size());
    // Behind the write that sends, so it ends after that; the write itself goes now.
    start_detached(lend(promises, "abc", io::more, &sent));
    CHECK_EQ(promised.came(), 0u);
    start_detached(lend(promises, {}, io::flush, &sent));
    CHECK_EQ(promised.came(), 3u);
    start_detached(lend(promises, "de", io::flush, &sent));
    CHECK_EQ(promised.came(), 3u); // one send at a time on a socket
    CHECK(pump(ring, [&] { return sent == 5; }));
    CHECK_EQ(promised.came(), 5u);
    const std::uint64_t before = ring.stats().enters;
    start_detached(lend(promises, {}, io::flush, &sent));
    CHECK_EQ(sent, 6); // nothing waits: it ends in the call, without the kernel
    CHECK_EQ(ring.stats().enters, before);
  }
  CHECK(pump(ring, [&] { return ring.table().in_use() == 0; }));
}

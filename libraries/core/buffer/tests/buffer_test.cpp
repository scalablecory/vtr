#include <vtr/buffer/chain.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/buffer/shared.hpp>
#include <vtr/testing/testing.hpp>

#include <cstring>
#include <string_view>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static_assert(sizeof(vtr::lease) == 40);
static_assert(sizeof(vtr::local_slice) == 16);
static_assert(sizeof(vtr::shared_slice) == 16);
static_assert(!std::is_copy_constructible_v<vtr::lease>);

namespace {
struct tracker {
  int releases = 0;
  std::byte* last = nullptr;
  static void release(void* ctx, std::byte* s) noexcept {
    auto* t = static_cast<tracker*>(ctx);
    ++t->releases;
    t->last = s;
  }
};

std::string_view text(std::span<const std::byte> b) {
  return {reinterpret_cast<const char*>(b.data()), b.size()};
}
void put(std::span<std::byte> dst, std::string_view s) {
  std::memcpy(dst.data(), s.data(), s.size());
}
} // namespace

TEST_CASE("buffer: lease regions, prepend and release") {
  alignas(64) static std::byte storage[256];
  tracker t;
  {
    vtr::lease l(storage, sizeof storage, &tracker::release, &t);
    l.clear(32);
    put(l.append(5), "hello");
    CHECK_EQ(text(l.bytes()), "hello");
    put(l.prepend(4), "abc:");
    CHECK_EQ(text(l.bytes()), "abc:hello");
    CHECK_EQ(l.headroom(), 28u);
    l.trim_front(4);
    l.trim_back(1);
    CHECK_EQ(text(l.bytes()), "hell");
    CHECK_EQ(l.tailroom(), 256u - 32u - 4u);
    vtr::lease m = std::move(l);
    CHECK_EQ(t.releases, 0);
  }
  CHECK_EQ(t.releases, 1);
  CHECK(t.last == storage);
}

TEST_CASE("buffer: borrowed lease never releases") {
  vtr::static_storage<64> s;
  auto l = s.borrow();
  CHECK_EQ(l.capacity(), 64u);
  l.reset();
  CHECK(l.empty());
}

TEST_CASE("buffer: shared slices keep storage alive until last release") {
  alignas(64) static std::byte storage[256];
  tracker t;
  vtr::lease l(storage, sizeof storage, &tracker::release, &t);
  l.clear(vtr::share_headroom<vtr::local_count>);
  put(l.append(11), "hello world");
  auto whole = vtr::share<vtr::local_count>(std::move(l));
  CHECK(l.empty()); // NOLINT(bugprone-use-after-move): moved-from state is specified
  auto world = whole.sub(6, 5);
  CHECK_EQ(text(world.bytes()), "world");
  CHECK_EQ(whole.use_count(), 2u);
  CHECK_EQ(world.backing_capacity(), 256u);
  whole.reset();
  CHECK_EQ(t.releases, 0);
  auto copy = world;
  world.reset();
  CHECK_EQ(t.releases, 0);
  copy.reset();
  CHECK_EQ(t.releases, 1);
}

TEST_CASE("buffer: a moved-from slice is empty") {
  alignas(64) static std::byte storage[128];
  tracker t;
  vtr::lease l(storage, sizeof storage, &tracker::release, &t);
  l.clear(vtr::share_headroom<vtr::local_count>);
  put(l.append(5), "hello");
  auto a = vtr::share<vtr::local_count>(std::move(l));
  auto b = std::move(a);
  // NOLINTBEGIN(bugprone-use-after-move): the moved-from state is specified
  CHECK(a.empty());
  CHECK_EQ(a.size(), 0u);
  CHECK(a.bytes().empty());
  // NOLINTEND(bugprone-use-after-move)
  CHECK_EQ(text(b.bytes()), "hello");
}

TEST_CASE("buffer: borrowing 4 GiB or more panics rather than truncating") {
  // Address space only (PROT_NONE, never touched), in a child process: the panic ends it.
  constexpr std::size_t big = std::size_t{1} << 32;
  void* p = ::mmap(nullptr, big + 1, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  REQUIRE(p != MAP_FAILED);
  auto* base = static_cast<std::byte*>(p);
  CHECK_EQ(vtr::lease::borrow({base, big - 1}).capacity(), 0xffffffffu);
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    auto l = vtr::lease::borrow({base, big + 1}); // capacity 1 if truncated
    vtr::testing::exit_child(l.capacity() == 1 ? 0 : 2);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(WIFSIGNALED(status) ||
        (WIFEXITED(status) && WEXITSTATUS(status) != 0 && WEXITSTATUS(status) != 2));
  ::munmap(p, big + 1);
}

TEST_CASE("buffer: share needs only the control block's size of headroom, and panics short of it") {
  using control = vtr::shared_control<vtr::local_count>;
  static_assert(vtr::share_headroom<vtr::local_count> >= sizeof(control));
  static_assert(vtr::share_headroom<vtr::local_count> % alignof(std::max_align_t) == 0);
  alignas(64) static std::byte storage[128];
  tracker t;
  {
    vtr::lease l(storage, sizeof storage, &tracker::release, &t);
    l.clear(sizeof(control)); // the bound share() asserts, below share_headroom when it rounds
    put(l.append(5), "hello");
    auto s = vtr::share<vtr::local_count>(std::move(l));
    CHECK_EQ(text(s.bytes()), "hello"); // the control block did not overwrite the payload
  }
  CHECK_EQ(t.releases, 1);
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    vtr::lease l(storage, sizeof storage, nullptr, nullptr);
    l.clear(sizeof(control) - 1);
    put(l.append(1), "x");
    [[maybe_unused]] auto s = vtr::share<vtr::local_count>(std::move(l));
    vtr::testing::exit_child(2); // reached only if share() did not panic
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(WIFSIGNALED(status) ||
        (WIFEXITED(status) && WEXITSTATUS(status) != 0 && WEXITSTATUS(status) != 2));
}

TEST_CASE("buffer: atomic slices share across copies") {
  alignas(64) static std::byte storage[128];
  tracker t;
  vtr::lease l(storage, sizeof storage, &tracker::release, &t);
  l.clear(vtr::share_headroom<vtr::atomic_count>);
  put(l.append(3), "abc");
  {
    auto a = vtr::share<vtr::atomic_count>(std::move(l));
    auto b = a;
    auto c = std::move(b);
    CHECK_EQ(a.use_count(), 2u);
  }
  CHECK_EQ(t.releases, 1);
}

TEST_CASE("buffer: chain find, copy and consume across segments") {
  alignas(64) static std::byte s1[128], s2[128];
  tracker t;
  auto mk = [&](std::byte* s, std::string_view v) {
    vtr::lease l(s, 128, &tracker::release, &t);
    l.clear(vtr::share_headroom<vtr::local_count>);
    put(l.append(static_cast<std::uint32_t>(v.size())), v);
    return vtr::share<vtr::local_count>(std::move(l));
  };
  vtr::chain<vtr::local_slice, 4> c;
  CHECK(c.push_back(mk(s1, "GET / HT")));
  CHECK(c.push_back(mk(s2, "TP/1.1\r\n")));
  CHECK_EQ(c.size(), 16u);
  auto cr = c.find(std::byte{'\r'});
  REQUIRE(cr.has_value());
  CHECK_EQ(*cr, 14u);
  char out[16];
  CHECK_EQ(c.copy_out(4, std::as_writable_bytes(std::span(out))), 12u);
  CHECK_EQ(std::string_view(out, 12), "/ HTTP/1.1\r\n");
  CHECK(c.at(9) == std::byte{'P'});
  c.consume(10);
  CHECK_EQ(t.releases, 1);
  CHECK_EQ(c.segments(), 1u);
  CHECK_EQ(c.size(), 6u);
  c.consume(6);
  CHECK_EQ(t.releases, 2);
}

TEST_CASE("buffer: io_vector is bounded") {
  vtr::io_vector<2> v;
  std::byte b[4]{};
  CHECK(v.push_back(b));
  CHECK(v.push_back(b));
  CHECK(!v.push_back(b));
  CHECK_EQ(v.total(), 8u);
}

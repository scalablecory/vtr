#include <vtr/buffer/chain.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/buffer/shared.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/reserved_addresses.hpp>
#include <vtr/testing/testing.hpp>

#include <atomic>
#include <cstring>
#include <string_view>
#include <thread>

using vtr::testing::reserved_addresses;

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

TEST_CASE("buffer: append copies text and bytes behind what is there") {
  std::byte storage[32];
  vtr::lease letter = vtr::lease::borrow(storage);
  letter.clear(4);
  CHECK_EQ(text(letter.append("hello")), "hello"); // without the literal's 0
  const std::string_view more = ", world";
  const auto went = letter.append(more);
  CHECK(went.data() == storage + 4 + 5);
  CHECK_EQ(text(went), more);
  const std::byte bytes[] = {std::byte{'!'}, std::byte{'?'}};
  letter.append(std::span<const std::byte>(bytes));
  CHECK_EQ(text(letter.bytes()), "hello, world!?");
  CHECK_EQ(letter.append("").size(), 0u);
  CHECK_EQ(letter.append(0).size(), 0u); // a count, not text
  CHECK_EQ(letter.size(), 14u);
}

TEST_CASE("buffer: append takes a literal whole, and no array that is written to") {
  std::byte storage[16];
  vtr::lease letter = vtr::lease::borrow(storage);
  letter.append("a\0b");
  CHECK_EQ(text(letter.bytes()), std::string_view("a\0b", 3));
  static const char no_text[4] = {'a', 'b', 'c', 'd'};
  CHECK(vtr::testing::panics([&] { letter.append(no_text); }));
  const auto takes_array = [](auto& to, char (&typed)[4]) {
    return requires { to.append(typed); };
  };
  char typed[4] = {'a', 'b', 'c', 'd'};
  CHECK(!takes_array(letter, typed)); // how much of it is text is not known
  letter.append(std::string_view(typed, 4));
  CHECK_EQ(letter.size(), 7u);
}

TEST_CASE("buffer: append fills the spare to its last byte, and panics one past it") {
  std::byte storage[8];
  vtr::lease letter = vtr::lease::borrow(storage);
  letter.clear(2);
  CHECK(vtr::testing::panics([&] { letter.append("1234567"); }));
  letter.append("123456");
  CHECK_EQ(letter.tailroom(), 0u);
  CHECK_EQ(letter.append("").size(), 0u);
  // A length whose low 32 bits would fit.
  const reserved_addresses space(std::size_t{1} << 32);
  REQUIRE(space.data() != nullptr);
  CHECK(vtr::testing::panics(
      [&] { letter.append(std::span<const std::byte>(space.data(), std::size_t{1} << 32)); }));
}

TEST_CASE("buffer: borrowing 4 GiB or more panics rather than truncating") {
  constexpr std::size_t big = std::size_t{1} << 32;
  const reserved_addresses space(big + 1);
  std::byte* const base = space.data();
  REQUIRE(base != nullptr);
  CHECK_EQ(vtr::lease::borrow({base, big - 1}).capacity(), 0xffffffffu);
  CHECK(vtr::testing::panics([base] {
    [[maybe_unused]] auto l = vtr::lease::borrow({base, big + 1}); // capacity 1 if truncated
  }));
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
  CHECK(vtr::testing::panics([] {
    vtr::lease l(storage, sizeof storage, nullptr, nullptr);
    l.clear(sizeof(control) - 1);
    put(l.append(1), "x");
    [[maybe_unused]] auto s = vtr::share<vtr::local_count>(std::move(l));
    vtr::testing::exit_child(0); // before s's destructor, whose panic would pass for share()'s
  }));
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

TEST_CASE("buffer: threads drop slices of one block, and the last gives it back") {
  for (int round = 0; round < 200; ++round) {
    alignas(16) std::byte storage[128];
    tracker t;
    // The memory is written to as it goes back, as an allocator does: a race with the other
    // threads' reads, unless each of them is over for the thread that gives it back.
    vtr::lease l(
        storage, sizeof storage,
        [](void* ctx, std::byte* memory) noexcept {
          std::memset(memory, 0, 128);
          tracker::release(ctx, memory);
        },
        &t);
    l.clear(vtr::share_headroom<vtr::atomic_count>);
    put(l.append(3), "abc");
    vtr::shared_slice mine = vtr::share<vtr::atomic_count>(std::move(l));
    std::atomic<int> right = 0;
    std::thread readers[3];
    for (std::thread& reader : readers)
      reader = std::thread([slice = mine, &right]() mutable {
        right += text(slice.bytes()) == "abc";
        slice.reset();
      });
    mine.reset();
    for (std::thread& reader : readers)
      reader.join();
    CHECK_EQ(right.load(), 3);
    CHECK_EQ(t.releases, 1);
  }
}

namespace {
// Leases for a chain, and the count of those given back.
struct lender {
  tracker given_back;
  std::byte storage[4][16]{};
  vtr::lease lend(std::size_t which, std::string_view bytes) {
    vtr::lease l(storage[which], 16, &tracker::release, &given_back);
    put(l.append(static_cast<std::uint32_t>(bytes.size())), bytes);
    return l;
  }
};
} // namespace

TEST_CASE("buffer: a moved-from chain is empty and can be used again") {
  lender from;
  vtr::chain<vtr::lease, 2> a;
  CHECK(a.push_back(from.lend(0, "hello")));
  CHECK(a.push_back(from.lend(1, "world")));
  vtr::chain<vtr::lease, 2> b = std::move(a);
  CHECK_EQ(b.size(), 10u);
  CHECK_EQ(b.segments(), 2u);
  // NOLINTBEGIN(bugprone-use-after-move): the moved-from state is specified
  CHECK_EQ(a.size(), 0u);
  CHECK_EQ(a.segments(), 0u);
  CHECK(!a.full());
  a.consume(a.size());
  CHECK(a.push_back(from.lend(2, "again")));
  CHECK_EQ(a.size(), 5u);

  a = std::move(b); // what it held goes back
  CHECK_EQ(from.given_back.releases, 1);
  CHECK_EQ(a.size(), 10u);
  CHECK_EQ(b.size(), 0u);
  CHECK_EQ(b.segments(), 0u);
  // NOLINTEND(bugprone-use-after-move)
  auto& self = a;
  a = std::move(self);
  CHECK_EQ(a.size(), 10u);
  CHECK_EQ(a.segments(), 2u);
  CHECK_EQ(text(a.segment(1).bytes()), "world");
  CHECK_EQ(from.given_back.releases, 1);
  a.consume(10);
  CHECK_EQ(from.given_back.releases, 3);
}

TEST_CASE("buffer: a chain of slices can be copied, and each copy keeps the storage") {
  alignas(64) static std::byte storage[128];
  tracker t;
  vtr::lease l(storage, sizeof storage, &tracker::release, &t);
  l.clear(vtr::share_headroom<vtr::local_count>);
  put(l.append(3), "abc");
  vtr::chain<vtr::local_slice, 2> a;
  CHECK(a.push_back(vtr::share<vtr::local_count>(std::move(l))));
  {
    vtr::chain<vtr::local_slice, 2> b = a;
    a = vtr::chain<vtr::local_slice, 2>();
    CHECK_EQ(t.releases, 0);
    CHECK_EQ(b.size(), 3u);
    a = b;
    CHECK_EQ(b.size(), 3u);
  }
  CHECK_EQ(t.releases, 0);
  CHECK_EQ(a.size(), 3u);
  a.consume(3);
  CHECK_EQ(t.releases, 1);
}

TEST_CASE("buffer: a piece of no bytes takes no place in a chain") {
  lender from;
  vtr::chain<vtr::lease, 2> c;
  for (int i = 1; i <= 5; ++i) {
    CHECK(c.push_back(from.lend(0, "")));
    CHECK_EQ(from.given_back.releases, i); // given back at once
  }
  CHECK_EQ(c.segments(), 0u);
  CHECK(c.push_back(from.lend(0, "ab")));
  CHECK(c.push_back(from.lend(1, "")));
  CHECK(c.push_back(from.lend(2, "cd")));
  CHECK(c.full());
  CHECK(c.push_back(from.lend(3, ""))); // room for nothing is there in a full one too
  CHECK_EQ(c.segments(), 2u);
  // Each turn of a loop that takes what lies in front gets bytes.
  c.consume(c.segment(0).size());
  CHECK_EQ(text(c.segment(0).bytes()), "cd");
  c.consume(c.segment(0).size());
  CHECK_EQ(c.segments(), 0u);
}

TEST_CASE("buffer: io_vector is bounded") {
  vtr::io_vector<2> v;
  std::byte b[4]{};
  CHECK(v.push_back(b));
  CHECK(v.push_back(b));
  CHECK(!v.push_back(b));
  CHECK_EQ(v.total(), 8u);
}

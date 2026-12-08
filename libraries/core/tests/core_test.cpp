#include <sys/wait.h>
#include <unistd.h>
#include <vtr/core/endian.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/testing/testing.hpp>

namespace {
struct item : vtr::list_hook, vtr::queue_hook {
  int v;
  explicit item(int x) : v(x) {}
};
} // namespace

TEST_CASE("core: intrusive list order and erase") {
  item a{1}, b{2}, c{3};
  vtr::intrusive_list<item> l;
  l.push_back(a);
  l.push_back(b);
  l.push_front(c);
  CHECK_EQ(l.size(), 3u);
  CHECK_EQ(l.front().v, 3);
  vtr::intrusive_list<item>::erase(a);
  CHECK(!a.linked());
  CHECK_EQ(l.pop_front()->v, 3);
  CHECK_EQ(l.pop_front()->v, 2);
  CHECK(l.empty());
}

TEST_CASE("core: intrusive queue fifo") {
  item a{1}, b{2};
  vtr::intrusive_queue<item> q;
  q.push(a);
  q.push(b);
  auto t = q.take();
  CHECK(q.empty());
  CHECK_EQ(t.pop()->v, 1);
  CHECK_EQ(t.pop()->v, 2);
  CHECK(t.pop() == nullptr);
}

TEST_CASE("core: intrusive queue knows its members and removes any of them") {
  item a{1}, b{2}, c{3}, d{4};
  vtr::intrusive_queue<item> q;
  CHECK(!a.queued());
  q.push(a);
  CHECK(a.queued()); // also as the last element
  q.push(b);
  q.push(c);
  CHECK(q.remove(b)); // middle
  CHECK(!b.queued());
  CHECK(!q.remove(b));
  CHECK(!q.remove(d)); // never queued
  CHECK(q.remove(c));  // the tail: pushes still append after a
  q.push(d);
  CHECK(q.remove(a)); // the head
  CHECK_EQ(q.pop()->v, 4);
  CHECK(q.empty());
  CHECK(!d.queued());
}

TEST_CASE("core: pushing an element already in a queue panics") {
  // In a child process: the panic ends it.
  const ::pid_t pid = ::fork();
  REQUIRE(pid >= 0);
  if (pid == 0) {
    item a{1}, b{2};
    vtr::intrusive_queue<item> q;
    q.push(a);
    q.push(b);
    q.push(a); // would make b's link point back at a: a cycle, and b lost on pop
    vtr::testing::exit_child(0);
  }
  int status = 0;
  REQUIRE(::waitpid(pid, &status, 0) == pid);
  CHECK(!(WIFEXITED(status) && WEXITSTATUS(status) == 0));
}

// The byte-order helpers run at compile time.
static_assert([] {
  std::byte b[8]{};
  vtr::store_be32(b, 0x01020304u);
  vtr::store_le32(b + 4, 0x01020304u);
  return vtr::load_be32(b) == 0x01020304u && vtr::load_le32(b + 4) == 0x01020304u &&
         vtr::load_be16(b) == 0x0102 && vtr::load_le16(b + 4) == 0x0304 &&
         vtr::load_le64(b) == 0x0102030404030201ull;
}());

TEST_CASE("core: byte order") {
  std::byte b[8]{};
  vtr::store_be32(b, 0x01020304u);
  CHECK_EQ(std::to_integer<int>(b[0]), 1);
  CHECK_EQ(vtr::load_be32(b), 0x01020304u);
  vtr::store_be16(b, 0xabcd);
  CHECK_EQ(vtr::load_be16(b), 0xabcd);
  vtr::store_le64(b, 0x1122334455667788ull);
  CHECK(vtr::load_le64(b) == 0x1122334455667788ull);
  CHECK_EQ(std::to_integer<int>(b[0]), 0x88);
  vtr::store_le32(b, 0x01020304u);
  CHECK_EQ(std::to_integer<int>(b[0]), 4);
  CHECK_EQ(vtr::load_le32(b), 0x01020304u);
  vtr::store_le16(b, 0xabcd);
  CHECK_EQ(std::to_integer<int>(b[0]), 0xcd);
  CHECK_EQ(vtr::load_le16(b), 0xabcd);
}

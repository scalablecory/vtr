// detail/service_book.hpp when the default pool, which holds the texts, refuses: a program of its
// own, whose pool is built to do that (vtr/allocators/testing/refuse_nth.hpp).
#include <vtr/neighbors/detail/service_book.hpp>

#include <cstddef>
#include <new>
#include <string_view>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/mdns/testing/browse_messages.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using mdns::testing::instance;
using mdns::testing::message;

namespace {

// For all but the texts: it never refuses.
struct own_memory {
  static void* allocate(std::size_t n, std::size_t align) noexcept {
    return ::operator new(n, std::align_val_t{align < 16 ? 16 : align}, std::nothrow);
  }
  static void deallocate(void* p, std::size_t, std::size_t align) noexcept {
    ::operator delete(p, std::align_val_t{align < 16 ? 16 : align});
  }
};

const io::ipv4_address nine = io::ipv4_address::from_octets(10, 0, 0, 9);

} // namespace

TEST_CASE("book: a text that found no memory is read a second later, and the old one stays till "
          "then") {
  time::instant now = time::instant{} + time::seconds(1000);
  net::detail::service_book<own_memory> book("_ipp._tcp", mdns::no_limit, {1, 2}, own_memory{});
  const std::size_t at = book.open(
      {.number = 1, .ipv4 = io::ipv4_address::from_octets(10, 0, 0, 1), .ipv4_prefix = 24}, now);
  const auto says = [&](std::string_view text) {
    message m = message().printer("Laser", "laser.local", nine).txt(instance("Laser"), text);
    book.heard(at, m.bytes(), io::ipv6_address::mapped(nine), now);
  };
  says("\3a=1");
  REQUIRE(book.work(now, 100));
  const auto found = book.take_news(false);
  REQUIRE(found);
  CHECK(found->text["a"] == "1");
  {
    refused_frames::refuse_nth refusal(1);
    says("\3a=2");
    REQUIRE(book.work(now, 100));
    CHECK_EQ(refusal.refused(), 1u);
  }
  CHECK(!book.take_news(false));
  book.each([](const net::service& one) { CHECK(one.text["a"] == "1"); });
  CHECK(book.next_news(now) > now);
  REQUIRE(book.next_news(now) <= now + time::seconds(1));
  now = book.next_news(now); // nobody says anything more
  REQUIRE(book.work(now, 100));
  const auto changed = book.take_news(false);
  REQUIRE(changed);
  CHECK(changed->what == net::service_change::changed);
  CHECK(changed->text["a"] == "2");
}

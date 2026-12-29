// No memory for a port of a program on every core (vtr/net/detail/doors.hpp): `operator new`
// refuses from a chosen request on. The core that opens the port hears of it, and the thread that
// accepts asks for no memory at all: in it a refusal would be the end of the program.
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <new>
#include <optional>
#include <span>
#include <vtr/net/detail/doors.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
int left = INT_MAX; // requests that are still granted
int asked = 0;

void* take(std::size_t size, std::size_t align) {
  ++asked;
  if (left == 0)
    throw std::bad_alloc();
  --left;
  void* const at = std::aligned_alloc(align, (size + align - 1) / align * align);
  if (at == nullptr)
    std::abort();
  return at;
}
} // namespace

void* operator new(std::size_t size) { return take(size, __STDCPP_DEFAULT_NEW_ALIGNMENT__); }
void* operator new(std::size_t size, std::align_val_t align) {
  return take(size, static_cast<std::size_t>(align));
}
void operator delete(void* at) noexcept { std::free(at); }
void operator delete(void* at, std::size_t) noexcept { std::free(at); }
void operator delete(void* at, std::align_val_t) noexcept { std::free(at); }
void operator delete(void* at, std::size_t, std::align_val_t) noexcept { std::free(at); }

namespace {

// Nobody ever comes.
struct empty_system {
  struct passed {};
  struct door {
    explicit door(const io::ipv6_endpoint& at) : at_(at) {}
    static std::expected<passed, io::error> accept() noexcept {
      return std::unexpected(would_wait);
    }
    [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept { return at_; }
    void close() noexcept {}
    io::ipv6_endpoint at_;
  };
  struct bell {
    void ring() noexcept {}
  };
  using watched = int;
  struct sleep {
    void ring() noexcept {}
    void wait(std::span<door* const> doors, std::span<watched> room,
              std::optional<time::duration>) noexcept {
      waited_at = doors.size();
      REQUIRE(room.size() > doors.size());
      all->quit();
    }
  };
  static constexpr io::error would_wait = io::error::canceled;
  static void drop(passed) noexcept {}
  static time::instant now() noexcept { return {}; }
  static void tell_still_runs(std::size_t) noexcept {}
  static void tell_dropped(std::uint64_t, const io::ipv6_endpoint&) noexcept {}

  static inline std::size_t waited_at = 0;
  static inline net::detail::doors<empty_system>* all = nullptr;
};
using doors = net::detail::doors<empty_system>;

io::ipv6_endpoint port(std::uint16_t number) { return {io::ipv6_address::any(), number}; }

// Whether the port opened when so many requests were granted; else it was out_of_space.
bool opens(doors& all, std::uint16_t number, int granted) {
  bool good = false;
  left = granted;
  try {
    all.listen(0, port(number), 0);
    good = true;
  } catch (const out_of_space& e) {
    left = INT_MAX;
    CHECK(e.is(errc::no_buffer_space));
  }
  left = INT_MAX;
  return good;
}

} // namespace

TEST_CASE("doors: without memory for a port, at whatever step, its core hears of it and goes on") {
  doors all(2);
  empty_system::all = &all;
  int refusals = 0;
  while (!opens(all, 80, refusals))
    ++refusals;
  CHECK(refusals > 2);
  CHECK(opens(all, 81, INT_MAX));
  all.keep();
  CHECK_EQ(empty_system::waited_at, 2U);
}

TEST_CASE("doors: the thread that accepts asks for no memory, however many ports there are") {
  doors all(2);
  empty_system::all = &all;
  for (std::uint16_t i = 0; i < 40; ++i)
    CHECK(opens(all, static_cast<std::uint16_t>(80 + i), INT_MAX));
  asked = 0;
  all.keep();
  CHECK_EQ(asked, 0);
  CHECK_EQ(empty_system::waited_at, 40U);
}

// The thread that accepts (vtr/net/detail/doors.hpp), over a system of this test's that writes
// down what the thread waits for. Whole programs on it: network_testing_cores_test.cpp.
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vector>
#include <vtr/net/detail/doors.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

// Nobody ever comes. The thread ends in its third wait.
struct quiet_system {
  struct passed {};
  struct door {
    explicit door(const io::ipv6_endpoint& at) : at_(at) {}
    static std::expected<passed, io::error> accept() noexcept {
      return std::unexpected(would_wait);
    }
    // Port 0 was asked for: the system chose 4000. None once it is closed.
    [[nodiscard]] io::ipv6_endpoint local_endpoint() const noexcept {
      return closed_ ? io::ipv6_endpoint{} : io::ipv6_endpoint{at_.address(), 4000};
    }
    void close() noexcept { closed_ = true; }
    io::ipv6_endpoint at_;
    bool closed_ = false;
  };
  struct bell {
    void ring() noexcept {}
  };
  struct sleep {
    void ring() noexcept {}
    void wait(std::span<door* const> doors, std::optional<time::duration> most) noexcept {
      waited_at.push_back(doors.size());
      without_end = !most;
      if (waited_at.size() == 1)
        all->listen(0, {io::ipv6_address::any(), 81}, 0); // another one, while it sleeps
      if (waited_at.size() == 3)
        all->quit();
    }
  };
  static constexpr io::error would_wait = io::error::canceled;
  static void drop(passed) noexcept {}
  static time::instant now() noexcept { return {}; }
  static void tell_still_runs(std::size_t) noexcept {}
  static void tell_dropped(std::uint64_t count, const io::ipv6_endpoint& at) noexcept {
    CHECK_EQ(count, 1U);
    told_port = at.port();
  }

  static inline std::vector<std::size_t> waited_at; // at how many doors, each time
  static inline int told_port = -1;
  static inline bool without_end = false;
  static inline net::detail::doors<quiet_system>* all = nullptr;
};

} // namespace

TEST_CASE("doors: the thread sleeps at every door that there is, from its first sleep on") {
  net::detail::doors<quiet_system> all(1);
  quiet_system::all = &all;
  all.listen(0, {io::ipv6_address::any(), 80}, 0);
  all.keep();
  CHECK(quiet_system::waited_at == std::vector<std::size_t>({1, 2, 2}));
  CHECK(quiet_system::without_end);
}

TEST_CASE(
    "doors: the line about connections that nobody got names the port that the system chose") {
  net::detail::doors<quiet_system> all(1);
  all.listen(0, {io::ipv6_address::any(), 0}, 0).count_dropped();
  all.close_all();
  CHECK_EQ(quiet_system::told_port, 4000);
}

TEST_CASE("doors: a port says where it listened after another thread has closed it") {
  net::detail::doors<quiet_system> all(1);
  const auto& there = all.listen(0, {io::ipv6_address::any(), 0}, 0);
  all.close_all();
  CHECK_EQ(there.local_endpoint().port(), 4000);
}

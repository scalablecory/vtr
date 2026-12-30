// The thread that accepts (vtr/net/detail/doors.hpp), over a system of this test's that writes
// down what the thread waits for. Whole programs on it: network_testing_cores_test.cpp.
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
#include <vtr/net/detail/doors.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

// Nobody ever comes. The thread ends in its third wait.
struct quiet_system {
  struct passed {};
  struct door {
    explicit door(const io::ipv6_endpoint& at) : at_(at) {
      ++tries;
      if (taken)
        io::raise_failure(io::error::address_in_use);
    }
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
  struct watched {};
  struct sleep {
    void ring() noexcept {}
    void wait(std::span<door* const> doors, std::span<watched>,
              std::optional<time::duration> most) noexcept {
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
  static inline bool taken = false;                 // the ports, by another program
  static inline int tries = 0;                      // to open one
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

namespace {
// Whether this core has the port then; else it is in use.
bool opens(net::detail::doors<quiet_system>& all, std::size_t core, std::uint16_t number) {
  try {
    all.listen(core, {io::ipv6_address::any(), number}, 0);
    return true;
  } catch (const state_conflict& e) {
    CHECK(e.is(errc::address_in_use));
    return false;
  }
}
} // namespace

TEST_CASE("doors: a port that one core could not open fails on all, until one tries it anew") {
  net::detail::doors<quiet_system> all(3);
  quiet_system::taken = true;
  quiet_system::tries = 0;
  CHECK(!opens(all, 0, 80));
  quiet_system::taken = false; // the other program has gone meanwhile
  CHECK(!opens(all, 1, 80));
  CHECK_EQ(quiet_system::tries, 1);
  CHECK(opens(all, 1, 81)); // another port
  CHECK(opens(all, 1, 80)); // a second time
  CHECK(opens(all, 2, 80)); // which had not asked before
  CHECK(opens(all, 0, 80));
  CHECK_EQ(quiet_system::tries, 3);
  CHECK(!opens(all, 0, 80)); // it has it
}

TEST_CASE("doors: a second try that fails is again the answer for all") {
  net::detail::doors<quiet_system> all(2);
  quiet_system::taken = true;
  quiet_system::tries = 0;
  CHECK(!opens(all, 0, 80));
  CHECK(!opens(all, 0, 80));
  quiet_system::taken = false;
  CHECK(!opens(all, 1, 80));
  CHECK_EQ(quiet_system::tries, 2);
  CHECK(opens(all, 1, 80));
}

TEST_CASE("doors: once a port was opened after all nobody hears of the try that failed") {
  net::detail::doors<quiet_system> all(2);
  const io::ipv6_endpoint at{io::ipv6_address::any(), 80};
  quiet_system::taken = true;
  CHECK(!opens(all, 0, 80));
  quiet_system::taken = false;
  all.leave(0, all.listen(0, at, 0));
  (void)all.round(); // which closes it
  CHECK(opens(all, 1, 80));
}

namespace {
// How the core's UDP socket at that port came: "ours", or who is the first to tell why not.
std::string_view datagrams(net::detail::doors<quiet_system>& all, std::size_t core,
                           net::detail::doors<quiet_system>::port& at, bool alone, bool shared) {
  const auto try_it = [](bool works) {
    if (!works)
      io::raise_failure(io::error::address_in_use);
    return 7;
  };
  bool not_the_first = false;
  try {
    const int its = all.open_datagrams(
        core, at, [&] { (void)try_it(alone); }, [&] { return try_it(shared); }, &not_the_first);
    CHECK_EQ(its, 7);
    return "ours";
  } catch (const state_conflict&) {
    return not_the_first ? "again" : "first";
  }
}
} // namespace

TEST_CASE("doors: that a UDP port is refused is told by one core, whichever step failed") {
  const io::ipv6_endpoint where{io::ipv6_address::any(), 80};
  quiet_system::taken = false;
  for (const bool alone : {false, true}) { // whether the first of the two steps works
    net::detail::doors<quiet_system> all(3);
    std::vector<net::detail::doors<quiet_system>::port*> at;
    for (std::size_t core = 0; core < 3; ++core)
      at.push_back(&all.listen(core, where, 0));
    CHECK_EQ(datagrams(all, 0, *at[0], alone, false), "first");
    CHECK_EQ(datagrams(all, 1, *at[1], alone, false), "again");
    CHECK_EQ(datagrams(all, 2, *at[2], true, true), "ours"); // the other program has gone
    CHECK_EQ(datagrams(all, 1, *at[1], false, true), "ours");
  }
  // One that comes when the first has left hears of it as well.
  net::detail::doors<quiet_system> all(2);
  auto& there = all.listen(0, where, 0);
  CHECK_EQ(datagrams(all, 0, there, true, false), "first");
  all.leave(0, there);
  CHECK(!opens(all, 1, 80));
  CHECK(opens(all, 1, 80));
}

TEST_CASE("doors: when the first core has its UDP socket, the others' failures are told once") {
  const io::ipv6_endpoint where{io::ipv6_address::any(), 80};
  quiet_system::taken = false;
  net::detail::doors<quiet_system> all(3);
  std::vector<net::detail::doors<quiet_system>::port*> at;
  for (std::size_t core = 0; core < 3; ++core)
    at.push_back(&all.listen(core, where, 0));
  CHECK_EQ(datagrams(all, 0, *at[0], true, true), "ours");
  // The port alone is not to be had now, and nobody asks for it.
  CHECK_EQ(datagrams(all, 1, *at[1], false, false), "first");
  CHECK_EQ(datagrams(all, 2, *at[2], false, false), "again");
  // Who listens after all have left begins anew.
  for (std::size_t core = 0; core < 3; ++core)
    all.leave(core, *at[core]);
  auto& anew = all.listen(1, where, 0);
  CHECK_EQ(datagrams(all, 1, anew, true, false), "first");
}

TEST_CASE("doors: a port says where it listened after another thread has closed it") {
  net::detail::doors<quiet_system> all(1);
  const auto& there = all.listen(0, {io::ipv6_address::any(), 0}, 0);
  all.close_all();
  CHECK_EQ(there.local_endpoint().port(), 4000);
}

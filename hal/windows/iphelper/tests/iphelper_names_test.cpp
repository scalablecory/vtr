// The watch of the name servers and suffixes. No test changes a setting of the machine: the
// real registry is only watched, and the changes are made up (made_up_registry).
#include <vtr/iphelper/testing/made_up_registry.hpp>

#include <atomic>
#include <functional>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/iocp/doorbell.hpp>
#include <vtr/iphelper/network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using iphelper::name_settings_watch;
using made_up = iphelper::testing::made_up_registry;

namespace {

struct counter {
  std::atomic<int> rings = 0;
  void ring() noexcept { ++rings; }
};

// Counts the rings at which the next change of the first key would have been missed.
struct early_counter {
  std::atomic<int> rings = 0, unarmed = 0;
  void ring() noexcept {
    if (made_up::armed[0] == nullptr)
      ++unarmed;
    ++rings;
  }
};

// Can be rung while it is const, and still a watch needs one that is not.
struct const_bell {
  void ring() const noexcept {}
};

// True once `done()` holds, within two seconds.
bool comes(const std::function<bool()>& done) {
  for (int i = 0; i < 400 && !done(); ++i)
    ::Sleep(5);
  return done();
}

} // namespace

TEST_CASE("iphelper names: a watch rings at its start and for each change, wherever it was") {
  const made_up windows;
  counter bell;
  const name_settings_watch watch(bell);
  CHECK_EQ(bell.rings.load(), 1);
  CHECK_EQ(made_up::asked.load(), 3);
  CHECK_EQ(made_up::rights, ::REGSAM{KEY_NOTIFY}); // nothing that writes
  CHECK(!made_up::waited);
  CHECK(made_up::below != FALSE); // each adapter has a key of its own below
  CHECK_EQ(made_up::filter, ::DWORD{REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET |
                                    REG_NOTIFY_THREAD_AGNOSTIC});
  int expected = 1;
  for (int round = 0; round < 3; ++round)
    for (std::size_t key = 0; key < 3; ++key) {
      REQUIRE(made_up::change(key));
      ++expected;
      REQUIRE(comes([&] { return bell.rings == expected; }));
    }
}

TEST_CASE("iphelper names: Windows is asked for the next change before the bell rings") {
  const made_up windows;
  early_counter bell;
  const name_settings_watch watch(bell);
  REQUIRE(made_up::change(0));
  REQUIRE(comes([&] { return bell.rings == 2; }));
  CHECK_EQ(bell.unarmed.load(), 0);
}

TEST_CASE("iphelper names: a doorbell of a port takes both watches in one word each") {
  iocp::port port;
  iocp::doorbell bell = iocp::doorbell::open(port);
  const iphelper::change_watch network(bell);
  const name_settings_watch names(bell);
  CHECK(iphelper::bell<const_bell>);
  CHECK(!iphelper::bell<const const_bell>);
  CHECK(!iphelper::bell<std::string>);
}

TEST_CASE("iphelper names: a key that does not exist is not watched, and the others are") {
  const made_up windows;
  made_up::missing = 2; // no policy
  counter bell;
  const name_settings_watch watch(bell);
  CHECK_EQ(made_up::asked.load(), 2);
  REQUIRE(made_up::change(0));
  CHECK(comes([&] { return bell.rings == 2; }));
}

TEST_CASE("iphelper names: a key that may not be watched is a failure, and nothing rings after") {
  const made_up windows;
  made_up::refused = 1;
  counter bell;
  bool thrown = false;
  try {
    const name_settings_watch watch(bell);
  } catch (const io_failure&) {
    thrown = true;
  }
  CHECK(thrown);
  CHECK_EQ(bell.rings.load(), 0);
}

TEST_CASE(
    "iphelper names: a key that is removed rings a last time, and the watch says it is lost") {
  const made_up windows;
  counter bell;
  {
    const name_settings_watch watch(bell);
    REQUIRE(made_up::change(1));
    CHECK(comes([&] { return bell.rings == 2; }));
    CHECK(!watch.lost());
    made_up::fail_asking_from = 4;
    REQUIRE(made_up::change(2));
    CHECK(comes([&] { return bell.rings == 3; }));
    CHECK(watch.lost());
    CHECK(made_up::armed[2] == nullptr);
    REQUIRE(made_up::change(0));
    CHECK(comes([&] { return bell.rings == 4; }));
  }
  CHECK_EQ(bell.rings.load(), 4);
}

TEST_CASE("iphelper names: the end waits for a call under way, and none comes after") {
  const made_up windows;
  for (int round = 0; round < 50; ++round) {
    made_up::begin_again();
    struct slow {
      std::atomic<int> began = 0, ended = 0;
      void ring() noexcept {
        ++began;
        ::Sleep(1);
        ++ended;
      }
    } bell;
    {
      const name_settings_watch watch(bell);
      for (std::size_t key = 0; key < 3; ++key)
        REQUIRE(made_up::change(key));
      if (round % 2 != 0)
        REQUIRE(comes([&] { return bell.began > 1; }));
    }
    const int began = bell.began;
    CHECK_EQ(bell.ended.load(), began);
    ::Sleep(2);
    CHECK_EQ(bell.began.load(), began);
  }
}

TEST_CASE("iphelper names: this machine's own registry can be watched, and gives nothing back "
          "that was not closed") {
  counter bell;
  {
    const name_settings_watch first(bell);
  } // what the pool makes for itself
  ::DWORD before = 0, after = 0;
  REQUIRE(::GetProcessHandleCount(::GetCurrentProcess(), &before) != 0);
  for (int i = 0; i < 50; ++i)
    const name_settings_watch watch(bell);
  REQUIRE(::GetProcessHandleCount(::GetCurrentProcess(), &after) != 0);
  CHECK(bell.rings >= 51);
  CHECK(after < before + 50); // three a watch, had they stayed
}

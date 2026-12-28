// The club of the guide (examples/club_door.cpp) while somebody waits at its door: the member goes
// or takes another password at each turn of the loop, and the old password opens no longer.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/testing/testing.hpp>

#define main guide_main
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreturn-type" // under this name it needs a return; nobody calls it
#if !defined(__clang__)                        // its lambdas are in no header that others include
#pragma GCC diagnostic ignored "-Wsubobject-linkage"
#endif
#include "../examples/club_door.cpp"
#pragma GCC diagnostic pop
#undef main

namespace {

constexpr crypto::argon2_cost cost{.memory_kib = 1024, .passes = 2};
constexpr crypto::argon2_cost old_cost{.memory_kib = 1024, .passes = 1};

// 10 us have passed at each look, so that a check is several slices.
struct ticking_clock {
  mutable std::int64_t looks = 0;
  time::instant now() const noexcept {
    return time::instant{} + time::microseconds(1 + 10 * looks++);
  }
};

// Another salt at each draw.
struct counting_source {
  std::uint8_t next = 1;
  bool fill(std::span<std::byte> out) noexcept {
    for (std::byte& b : out)
      b = std::byte{next++};
    return true;
  }
};

struct place {
  ticking_clock clock;
  exec::executor ex{clock};
  counting_source chance;
  passwords::keeper passwords{ex, crypto::weak_cost{cost}, chance};
  club door{passwords, {}};

  std::string kept(std::string_view typed, const crypto::argon2_cost& at = cost) {
    return std::string(crypto::keep_password(typed, crypto::weak_cost{at}, chance).view());
  }
};

enum class event { nothing, another_password, gone, name_of_another };

// Ada, whose line was kept at `at`, knocks with her password, and after `turns` turns `what`
// happens. Whether she comes in; nothing when the login had ended before.
std::optional<bool> knocks(const crypto::argon2_cost& at, int turns, event what) {
  place p;
  const std::string first = p.kept("first", at);
  p.door.members["ada"] = first;
  auto login = p.door.opens_for("ada", "first");
  login.handle().resume();
  for (int i = 0; i < turns && !login.done(); ++i)
    REQUIRE(p.ex.run_ready(1) == 1);
  if (login.done())
    return std::nullopt;
  std::string then = first;
  if (what == event::another_password)
    then = p.kept("second");
  if (what == event::name_of_another)
    then = p.kept("another's", old_cost);
  if (what == event::gone)
    p.door.members.erase("ada");
  else
    p.door.members["ada"] = then;
  for (int i = 0; !login.done(); ++i) {
    REQUIRE(i < 10'000);
    REQUIRE(p.ex.run_ready(1) == 1);
  }
  if (what == event::gone)
    CHECK(!p.door.members.contains("ada"));
  else if (what != event::nothing)
    CHECK_EQ(p.door.members["ada"], then); // what she typed is not kept in the place of it
  else
    CHECK_EQ(p.door.members["ada"] == first, at.passes == cost.passes); // an old line is kept anew
  return bool(login.handle().promise().take());
}

// At each turn of a login. The number of turns that it has.
int at_each_turn(const crypto::argon2_cost& at, event what, bool opens) {
  int turns = 0;
  while (const std::optional<bool> came_in = knocks(at, turns, what)) {
    CHECK_EQ(*came_in, opens);
    ++turns;
  }
  return turns;
}

} // namespace

TEST_CASE("club: a password that was changed while its login waited opens no longer") {
  const int plain = at_each_turn(cost, event::nothing, true);
  const int anew = at_each_turn(old_cost, event::nothing, true);
  CHECK(plain > 3);
  CHECK(anew > plain + 3); // the line is kept again after the check, in turns of its own
  CHECK_EQ(at_each_turn(cost, event::another_password, false), plain);
  CHECK_EQ(at_each_turn(old_cost, event::another_password, false), anew);
}

TEST_CASE("club: who leaves while a login waits is not let in, nor a member again") {
  CHECK(at_each_turn(cost, event::gone, false) > 3);
  CHECK(at_each_turn(old_cost, event::gone, false) > 3);
}

TEST_CASE("club: the password of who left does not open for who has the name now") {
  CHECK(at_each_turn(cost, event::name_of_another, false) > 3);
  CHECK(at_each_turn(old_cost, event::name_of_another, false) > 3);
}

TEST_CASE("club: two logins of one member both come in when the first keeps her line anew") {
  place p;
  const std::string old = p.kept("first", old_cost);
  p.door.members["ada"] = old;
  auto one = p.door.opens_for("ada", "first");
  auto two = p.door.opens_for("ada", "first");
  one.handle().resume();
  two.handle().resume();
  for (int i = 0; !one.done() || !two.done(); ++i) {
    REQUIRE(i < 10'000);
    REQUIRE(p.ex.run_ready(1) == 1);
  }
  CHECK(bool(one.handle().promise().take()));
  CHECK(bool(two.handle().promise().take()));
  CHECK(p.door.members["ada"] != old);
}

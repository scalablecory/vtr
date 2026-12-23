// Host test of when the idle source writes the TSC-deadline register (src/deadline.hpp),
// over a register that records its writes. A shot can be taken before a write reaches the
// register, right after it, or later, and by the guest's clock a little early, as a
// hypervisor may deliver it. What the model leaves out: the interrupt flag, the halt and
// other interrupts (tick_demo_qemu has them).
#include "../src/deadline.hpp"

#include <vtr/random/entropy.hpp>
#include <vtr/testing/testing.hpp>

namespace detail = vtr::x86_64::detail;

namespace {

enum class shot { stays, before_write, after_write };

struct core {
  volatile std::uint64_t armed = 0; // core_block::timer_armed
  std::uint64_t deadline_register = 0;
  int writes = 0;

  // The timer's interrupt: the register is empty again, and the handler says so.
  void take_shot() {
    deadline_register = 0;
    armed = 0;
  }
  void arm(std::uint64_t target, std::uint64_t now, shot when = shot::stays) {
    detail::arm_by(armed, target, now, [&](std::uint64_t tick) {
      if (when == shot::before_write)
        take_shot();
      ++writes;
      deadline_register = tick;
      if (when == shot::after_write)
        take_shot();
    });
  }
  bool spent(std::uint64_t now) const { return detail::shot_spent(armed, now); }
};

} // namespace

TEST_CASE("deadline: a later deadline leaves the earlier tick armed") {
  core c;
  c.arm(1000, 10);
  c.arm(2000, 20);
  c.arm(1001, 30);
  CHECK_EQ(c.writes, 1);
  CHECK_EQ(c.deadline_register, 1000u);
  CHECK(!c.spent(30));
}

TEST_CASE("deadline: the tick already armed is not written again") {
  core c;
  c.arm(1000, 10);
  c.arm(1000, 20);
  CHECK_EQ(c.writes, 1);
}

TEST_CASE("deadline: an earlier deadline is written, by one tick too") {
  core c;
  c.arm(1000, 10);
  c.arm(999, 20);
  CHECK_EQ(c.writes, 2);
  CHECK_EQ(c.deadline_register, 999u);
  CHECK(!c.spent(998));
}

TEST_CASE("deadline: a tick that has passed does not count as armed") {
  // Its interrupt has not come yet, so the handler has not cleared it.
  core at_the_tick, one_before;
  at_the_tick.arm(1000, 10);
  CHECK(at_the_tick.spent(1000));
  at_the_tick.arm(2000, 1000);
  CHECK_EQ(at_the_tick.writes, 2);
  CHECK_EQ(at_the_tick.deadline_register, 2000u);
  one_before.arm(1000, 10);
  CHECK(!one_before.spent(999));
  one_before.arm(2000, 999);
  CHECK_EQ(one_before.writes, 1);
}

TEST_CASE("deadline: after a shot was taken the next deadline is written") {
  core c;
  c.arm(1000, 10);
  c.take_shot(); // early: the clock still reads less than its tick
  CHECK(c.spent(990));
  c.arm(2000, 990);
  CHECK_EQ(c.writes, 2);
  CHECK_EQ(c.deadline_register, 2000u);
  CHECK(!c.spent(991));
}

TEST_CASE("deadline: a shot taken right after the write, early, is not halted on") {
  core c;
  c.arm(1000, 995, shot::after_write);
  CHECK_EQ(c.deadline_register, 0u);
  CHECK(c.spent(996));
  c.arm(1000, 996);
  CHECK_EQ(c.writes, 2);
  CHECK(!c.spent(997));
}

TEST_CASE("deadline: an older shot taken before the write costs one more write") {
  core c;
  c.arm(1000, 10);
  c.arm(900, 890, shot::before_write);
  CHECK_EQ(c.deadline_register, 900u);
  CHECK(c.spent(891)); // not known to be armed, so not halted on
  c.arm(900, 892);
  CHECK_EQ(c.writes, 3);
  CHECK(!c.spent(893));
}

TEST_CASE("deadline: a core that may halt has a tick armed, by its deadline") {
  vtr::random::seeded_source random{12};
  const auto below = [&](std::uint64_t n) {
    std::byte raw[8];
    random.fill(raw);
    std::uint64_t v = 0;
    for (const std::byte b : raw)
      v = v << 8 | static_cast<std::uint64_t>(b);
    return v % n;
  };
  core c;
  std::uint64_t now = 1;
  int halts = 0, waits = 0;
  bool safe = true;
  for (; waits < 100'000; ++waits) {
    now += below(20);
    const std::uint64_t target = now + 1 + below(60);
    if (c.deadline_register != 0 && below(8) == 0)
      c.take_shot();
    const std::uint64_t when = below(10);
    c.arm(target, now,
          when == 0   ? shot::before_write
          : when == 1 ? shot::after_write
                      : shot::stays);
    now += below(3);
    if (c.spent(now))
      continue;
    ++halts;
    safe = safe && c.deadline_register > now && c.deadline_register <= target;
  }
  CHECK(safe);
  CHECK(halts > waits / 2);
  CHECK(c.writes < waits);
}

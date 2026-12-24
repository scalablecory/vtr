// When the idle source writes its synthetic timer's count, on the scripted hypervisor
// (testing/hypervisor_model.hpp), with the timer's interrupt by vector and by message. The
// rule itself is x86_64_deadline_test's; here is what this timer adds to it: a count that
// expires by the reference time, an expiry that disables the timer, a message that finds its
// slot full, and a reference time that jumps when a partition is restored. The halt and the
// real interrupts are in hyperv_timer_direct_qemu and hyperv_timer_message_qemu.
#include <algorithm>
#include <cstdint>
#include <memory>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/testing/hypervisor_model.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace model = hyperv::testing;

namespace {

constexpr hyperv::features by_vector{~std::uint64_t{0}, true};
constexpr hyperv::features by_message{~std::uint64_t{0}, false};

// A core's armed tick, and the timer interrupt's handler, which runs as soon as the
// hypervisor asserts it: also in the middle of the write that arms a count already reached.
struct core_state {
  model::hypervisor host;
  volatile std::uint64_t armed = 0; // core_block::timer_armed
  std::size_t taken = 0;            // interrupts

  void take_interrupts() {
    if (taken != host.interrupts.size())
      armed = 0;
    taken = host.interrupts.size();
  }
};
struct core_access {
  core_state* core;
  std::uint64_t read(hyperv::reg which) const noexcept { return core->host.read(which); }
  void write(hyperv::reg which, std::uint64_t value) const noexcept {
    core->host.write(which, value);
    core->take_interrupts();
  }
  void make_executable(std::uint64_t) const noexcept {}
};

struct fixture {
  core_state core;
  std::unique_ptr<hyperv::page> messages = std::make_unique<hyperv::page>();
  std::unique_ptr<hyperv::page> events = std::make_unique<hyperv::page>();
  hyperv::basic_synic<core_access> synic{by_vector, *messages, *events, core_access{&core}};
  hyperv::basic_one_shot_timer<core_access> timer;

  explicit fixture(const hyperv::features& offered) : timer(offered, 0x20, core_access{&core}) {
    synic.enable_source(hyperv::timer_source, 0x20);
  }
  void advance_to(std::uint64_t time) {
    core.host.advance_to(time);
    core.take_interrupts();
  }
  // What wait() does before its cli. `ticks`: the deadline; the clock is read at `now`.
  void arm(std::uint64_t ticks, std::uint64_t now) {
    while (synic.take(hyperv::timer_source)) {
    }
    timer.arm_by(core.armed, time::instant{static_cast<std::int64_t>(ticks * 100)}, now);
  }
  void arm(std::uint64_t ticks) { arm(ticks, core.host.now); }
  [[nodiscard]] bool spent() const { return x86_64::shot_spent(core.armed, core.host.now); }
  [[nodiscard]] auto writes() const {
    return std::ranges::count(core.host.writes, hyperv::reg::timer0_count) - at_start;
  }
  std::ptrdiff_t at_start = std::ranges::count(core.host.writes, hyperv::reg::timer0_count);
};

template <class Case>
void in_both_modes(Case run) {
  for (const auto& offered : {by_vector, by_message}) {
    const auto f = std::make_unique<fixture>(offered);
    f->advance_to(10);
    run(*f);
    CHECK_EQ(f->core.host.faults, 0);
  }
}

} // namespace

TEST_CASE("a later deadline leaves the earlier count armed, which expires") {
  in_both_modes([](fixture& f) {
    f.arm(1000);
    f.arm(2000);
    f.arm(1001);
    CHECK_EQ(f.writes(), 1);
    CHECK(!f.spent());
    f.advance_to(999);
    CHECK_EQ(f.core.taken, 0u);
    f.advance_to(1000);
    CHECK_EQ(f.core.taken, 1u);
    CHECK(f.spent());
  });
}
TEST_CASE("a nearer deadline after a later one is written and met") {
  in_both_modes([](fixture& f) {
    f.arm(2000);
    f.arm(500);
    CHECK_EQ(f.writes(), 2);
    f.advance_to(500);
    CHECK_EQ(f.core.taken, 1u);
  });
}
TEST_CASE("an expiry disables the timer, and the next deadline arms it again") {
  in_both_modes([](fixture& f) {
    for (std::uint64_t round = 1; round <= 5; ++round) {
      f.arm(round * 1000);
      CHECK(!f.spent());
      f.advance_to(round * 1000);
      CHECK_EQ(f.core.taken, round);
    }
    CHECK_EQ(f.writes(), 5);
  });
}
TEST_CASE("an expiry before its count by the clock does not count as armed") {
  in_both_modes([](fixture& f) {
    f.arm(1000);
    f.timer.arm(1); // the hypervisor's early shot
    CHECK_EQ(f.core.taken, 1u);
    CHECK(f.spent());
    f.arm(2000);
    CHECK(!f.spent());
    f.advance_to(2000);
    CHECK_EQ(f.core.taken, 2u);
  });
}
TEST_CASE("a count reached before it was written is not halted on") {
  in_both_modes([](fixture& f) {
    f.advance_to(100);
    f.arm(80, 70); // the clock was read at 70, and the write came at 100
    CHECK_EQ(f.core.taken, 1u);
    CHECK_EQ(f.core.armed, 0u);
    CHECK(f.spent());
  });
}
TEST_CASE("a deadline already past is armed for the next tick") {
  in_both_modes([](fixture& f) {
    f.advance_to(700);
    f.arm(300);
    CHECK_EQ(f.core.armed, 701u);
    f.advance_to(701);
    CHECK_EQ(f.core.taken, 1u);
    CHECK(f.spent());
  });
}
TEST_CASE("a count whose expiry never comes is armed again once it has passed") {
  in_both_modes([](fixture& f) {
    f.arm(1000);
    f.timer.arm(0); // stops the timer: the hypervisor lost it
    f.advance_to(1000);
    CHECK_EQ(f.core.taken, 0u);
    CHECK(f.spent());
    f.arm(3000);
    CHECK_EQ(f.core.armed, 3000u);
    f.advance_to(3000);
    CHECK_EQ(f.core.taken, 1u);
  });
}
TEST_CASE("an expiry whose message finds its slot full comes when the slot is emptied") {
  fixture f(by_message);
  f.advance_to(10);
  f.arm(1000);
  f.synic.mask_source(hyperv::timer_source);
  f.core.host.post(hyperv::timer_source, 7, 0, std::byte{});
  f.synic.enable_source(hyperv::timer_source, 0x20);
  f.advance_to(1000);
  CHECK_EQ(f.core.taken, 0u);
  CHECK(f.spent());
  f.arm(3000); // takes both messages: the second's interrupt comes as the slot is freed
  CHECK_EQ(f.core.taken, 1u);
  CHECK(!f.spent());
  f.advance_to(3000);
  CHECK_EQ(f.core.taken, 2u);
}
TEST_CASE("a reference time that jumps ahead or back loses no deadline") {
  // The count is a time of the same clock as the deadline, and the hypervisor keeps it.
  in_both_modes([](fixture& f) {
    f.arm(1000);
    f.advance_to(900'000);
    CHECK_EQ(f.core.taken, 1u);
    f.arm(901'000);
    CHECK(!f.spent());
    f.advance_to(500); // back: what was armed is now far off, and a deadline is nearer
    f.arm(1500);
    CHECK_EQ(f.writes(), 3);
    f.advance_to(1500);
    CHECK_EQ(f.core.taken, 2u);
  });
}

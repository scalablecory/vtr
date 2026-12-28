// pi::computer: the parts that sit in its loop, what a start-up may refuse, and the questions to
// the firmware that hold nobody up, also while it is silent, late, wrong or asked by others.
#include "bench.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/raspberry_pi/card_slot.hpp>
#include <vtr/raspberry_pi/computer.hpp>
#include <vtr/raspberry_pi/usb_port.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/usb/testing/sim_host.hpp>
#include <vtr/usb/testing/sim_keyboard.hpp>

using namespace pi_tests;
namespace pi = vtr::raspberry_pi;
using bcm2835::mailbox_error;
using bcm2835::property_error;
using time::milliseconds;
using time::seconds;

namespace {

using computer_type = sim_chip::computer_type;

struct desk {
  sim::world world{};
  sim_chip chip{world};
  computer_type computer{chip};
  ~desk() {
    CHECK_EQ(chip.strange, 0u);
    CHECK_EQ(chip.mailbox.s.faults(), 0u);
  }
  [[nodiscard]] time::instant now() const { return world.now(); }
};

// One answer, and when it came.
template <class Answer>
struct heard {
  std::optional<Answer> answer{};
  time::instant at{};
};
task<void> ask_heat(desk& on, heard<pi::heat>& out) {
  out.answer.emplace(co_await on.computer.temperature());
  out.at = on.now();
}

} // namespace

TEST_CASE("pi computer: it tells the heat and the power supply, with an interrupt for each") {
  desk one;
  one.chip.firmware.temperature_mc = 47'500;
  one.computer.run([](desk& on) -> task<void> {
    const auto began = on.now();
    const auto heat = co_await on.computer.temperature();
    CHECK(heat.known());
    CHECK_EQ(std::string(heat.why()), "");
    CHECK_EQ(heat.degrees(), 48);
    CHECK_EQ(std::string(heat.text().view()), "48 \xc2\xb0"
                                              "C");
    const auto good = co_await on.computer.power_supply();
    CHECK(good.known());
    CHECK(!good.weak());
    CHECK(!good.was_weak());
    on.chip.firmware.throttle_sticky = 1u << 16;
    const auto was = co_await on.computer.power_supply();
    CHECK(!was.weak());
    CHECK(was.was_weak());
    on.chip.firmware.throttle_now = 1u;
    on.chip.firmware.throttle_sticky = 0;
    const auto weak = co_await on.computer.power_supply();
    CHECK(weak.weak());
    CHECK(weak.was_weak());
    CHECK(on.now() - began < milliseconds(1));
  }(one));
  CHECK_EQ(one.chip.interrupts(pi::mailbox_interrupt), 4u);
}

TEST_CASE("pi computer: the other conditions of the processor are no weak power supply") {
  desk one;
  one.chip.firmware.throttle_now = 0xe;
  one.chip.firmware.throttle_sticky = 0xeu << 16;
  one.computer.run([](desk& on) -> task<void> {
    const auto supply = co_await on.computer.power_supply();
    CHECK(supply.known());
    CHECK(!supply.weak());
    CHECK(!supply.was_weak());
    CHECK(supply.state().arm_capped());
  }(one));
}

TEST_CASE("pi computer: without its interrupt an answer comes at the next look") {
  for (const bool bound : {true, false}) {
    desk one;
    if (bound)
      one.chip.break_line(pi::mailbox_interrupt);
    else
      one.chip.unbound = pi::mailbox_interrupt;
    one.computer.run([](desk& on) -> task<void> {
      for (int each = 0; each < 3; ++each) {
        const auto began = on.now();
        const auto heat = co_await on.computer.temperature();
        CHECK(heat.known());
        CHECK(on.now() - began <= pi::look_period);
      }
      on.chip.mailbox.late = true; // while one is out, the loop looks at each period
      heard<pi::heat> heat;
      start_detached(ask_heat(on, heat));
      co_await on.computer.time().sleep_for(milliseconds(1));
      CHECK_EQ(on.chip.mailbox.held.size(), 1u);
      CHECK(on.computer.next_deadline() == on.now() + pi::look_period);
      on.chip.mailbox.answer_held();
      co_await on.computer.time().sleep_for(pi::look_period);
      CHECK(heat.answer.has_value());
    }(one));
    CHECK_EQ(one.chip.interrupts(pi::mailbox_interrupt), 0u);
  }
}

TEST_CASE("pi computer: a silent firmware is not known, and known again when it is back") {
  desk one;
  one.computer.run([](desk& on) -> task<void> {
    CHECK((co_await on.computer.temperature()).known());
    on.chip.mailbox.stopped = true;
    constexpr int places = static_cast<int>(bcm2835::testing::mailbox_model::places);
    for (int each = 0; each < 3 * places; ++each) { // until it is full, and on
      const auto began = on.now();
      const auto heat = co_await on.computer.temperature();
      CHECK(!heat.known());
      CHECK_EQ(
          std::string(heat.why()),
          bcm2835::describe(each < places / 2 ? mailbox_error::no_answer : mailbox_error::busy));
      CHECK(on.now() - began == bcm2835::mailbox_wait);
      const auto supply = co_await on.computer.power_supply();
      CHECK(!supply.known());
      CHECK(!supply.weak());
      CHECK(!supply.was_weak());
      co_await on.computer.time().sleep_for(seconds(5));
    }
    on.chip.firmware.temperature_mc = 61'000;
    on.chip.mailbox.go_on();
    const auto back = co_await on.computer.temperature();
    CHECK(back.known());
    CHECK_EQ(back.degrees(), 61);
    CHECK((co_await on.computer.power_supply()).known());
    // The first question after that is a second late at most, and those behind it are not.
    const auto began = on.now();
    CHECK((co_await on.computer.temperature()).known());
    CHECK(on.now() - began <= bcm2835::mailbox_wait);
    const auto again = on.now();
    CHECK((co_await on.computer.temperature()).known());
    CHECK(on.now() - again < milliseconds(1));
  }(one));
}

TEST_CASE("pi computer: it is not destroyed while the firmware may still write into it") {
  // Asked, and not answered in time; and by a part's question, which holds the core.
  for (const bool held : {false, true}) {
    const auto [ended, why] = vtr::testing::panics_with([held] {
      const auto one = std::make_unique<desk>();
      one->chip.mailbox.late = true;
      if (held)
        (void)end_of([&] { (void)one->computer.check(); });
      else
        CHECK(!one->computer.run([](desk& on) -> task<bool> {
          const auto heat = co_await on.computer.temperature();
          co_return heat.known();
        }(*one)));
    });
    CHECK(ended);
    CHECK(why.contains("still owes it an answer"));
  }
  // Once it has answered, late as it was, the mailbox interrupts no more.
  sim::world world;
  sim_chip chip(world);
  {
    computer_type computer(chip);
    chip.mailbox.late = true;
    computer.run([](computer_type& on) -> task<void> {
      const auto heat = co_await on.temperature();
      CHECK(!heat.known());
    }(computer));
    chip.mailbox.answer_held();
  }
  CHECK(!chip.mailbox.to_arm.empty());
  CHECK(!chip.mailbox.interrupts());
}

TEST_CASE("pi computer: a late answer to a question that nobody asks any more is no answer") {
  desk one;
  one.computer.run([](desk& on) -> task<void> {
    on.chip.mailbox.late = true;
    on.chip.firmware.temperature_mc = 40'000;
    CHECK(!(co_await on.computer.temperature()).known());
    on.chip.mailbox.answer_held();
    on.chip.mailbox.late = false;
    co_await on.computer.time().sleep_for(seconds(1));
    CHECK(on.chip.mailbox.to_arm.empty());
    on.chip.firmware.temperature_mc = 50'000;
    const auto heat = co_await on.computer.temperature();
    CHECK(heat.known());
    CHECK_EQ(heat.degrees(), 50);
  }(one));
}

TEST_CASE("pi computer: an answer at any moment around the limit is the one to its own question") {
  int in_time = 0, too_late = 0;
  for (time::duration after = bcm2835::mailbox_wait - milliseconds(30);
       after < bcm2835::mailbox_wait * 3 + milliseconds(30); after += milliseconds(3)) {
    desk one;
    one.chip.mailbox.late = true;
    one.chip.firmware.temperature_mc = 40'000;
    one.world.after(after, [&one] { // one of the two is asked at that time, or just was
      one.chip.mailbox.answer_held();
      one.chip.mailbox.late = false;
    });
    one.computer.run(
        [](desk& on, time::instant answered, int& first_known, int& first_not) -> task<void> {
          for (int each = 0; each < 6; ++each) {
            const auto began = on.now();
            const auto heat = co_await on.computer.temperature();
            const auto supply = co_await on.computer.power_supply();
            if (each == 0)
              ++(heat.known() ? first_known : first_not);
            if (heat.known())
              CHECK_EQ(heat.degrees(), 40);
            CHECK(!supply.weak() && !supply.was_weak()); // no heat is taken for it
            CHECK(on.now() - began <= bcm2835::mailbox_wait * 4);
            if (began >= answered + bcm2835::mailbox_wait)
              CHECK(heat.known() && supply.known());
          }
          CHECK(on.now() >= answered);
        }(one, one.now() + after, in_time, too_late));
  }
  CHECK(in_time > 5);
  CHECK(too_late > 500);
}

TEST_CASE("pi computer: a wrong answer says why it is none") {
  struct row {
    void (*fault)(bcm2835::testing::firmware_model&, bool on);
    const char* why;
  };
  const row rows[] = {
      {[](auto& firmware, bool on) { firmware.unknown_tags = on; },
       bcm2835::describe(property_error::tag_unanswered)},
      {[](auto& firmware, bool on) { firmware.short_answer = on; },
       bcm2835::describe(property_error::short_value)},
      {[](auto& firmware, bool on) { firmware.wrong_id = on; },
       bcm2835::describe(bcm2835::firmware_refusal::bad_answer)},
  };
  for (const row& r : rows) {
    desk one;
    one.computer.run([](desk& on, const row& now) -> task<void> {
      now.fault(on.chip.firmware, true);
      const auto heat = co_await on.computer.temperature();
      CHECK(!heat.known());
      CHECK_EQ(std::string(heat.why()), now.why);
      now.fault(on.chip.firmware, false);
      CHECK((co_await on.computer.temperature()).known());
    }(one, r));
  }
}

TEST_CASE("pi computer: the largest heat that an answer can hold has room in its text") {
  const pi::heat most{std::array<std::uint32_t, 2>{0, 0xffff'ffff}};
  CHECK_EQ(most.degrees(), 4'294'967);
  CHECK_EQ(most.text().size(), 11u);
}

TEST_CASE("pi computer: a heat that is not known has no number") {
  const pi::heat unknown{std::unexpected(bcm2835::firmware_error::of(mailbox_error::no_answer))};
  const auto [ended, why] = vtr::testing::panics_with([&] {
    volatile int degrees = unknown.degrees();
    (void)degrees;
  });
  CHECK(ended);
  CHECK(why.contains("said_"));
}

TEST_CASE("pi computer: several tasks that ask at once get the same answer") {
  desk one;
  one.computer.run([](desk& on) -> task<void> {
    heard<pi::heat> first, second;
    start_detached(ask_heat(on, first));
    start_detached(ask_heat(on, second));
    const auto heat = co_await on.computer.temperature();
    CHECK(heat.known());
    REQUIRE(first.answer.has_value());
    REQUIRE(second.answer.has_value());
    CHECK_EQ(first.answer->degrees(), 47);
    CHECK_EQ(second.answer->degrees(), 47);
    CHECK_EQ(on.chip.mailbox.calls, 1u);
  }(one));
}

TEST_CASE("pi computer: a task that ends while it asks leaves the others their answers") {
  desk one;
  one.computer.run([](desk& on) -> task<void> {
    on.chip.mailbox.late = true;
    heard<pi::heat> gone, kept;
    auto asks = std::make_optional(ask_heat(on, gone));
    asks->handle().resume();
    start_detached(ask_heat(on, kept));
    asks.reset(); // while the firmware has the question
    on.chip.mailbox.answer_held();
    co_await on.computer.time().sleep_for(milliseconds(1));
    CHECK(!gone.answer.has_value());
    CHECK(kept.answer.has_value());

    // And between the answer and its turn.
    kept.answer.reset();
    asks.emplace(ask_heat(on, gone));
    asks->handle().resume();
    start_detached(ask_heat(on, kept));
    on.chip.mailbox.answer_held();
    (void)on.chip.poll(); // the interrupt
    (void)on.computer.poll();
    asks.reset();
    co_await on.computer.time().sleep_for(milliseconds(1));
    CHECK(!gone.answer.has_value());
    CHECK(kept.answer.has_value());
  }(one));
}

TEST_CASE("pi computer: a part that is started while a question is out harms neither") {
  desk one;
  usb::testing::keyboard_model keyboard;
  one.chip.usb.attach(&keyboard);
  pi::usb_port usb(one.computer);
  one.computer.run([](desk& on, pi::usb_port<computer_type>& port) -> task<void> {
    heard<pi::heat> asked;
    start_detached(ask_heat(on, asked));
    port.start(); // it asks too, holds the core, and drops the answer to the first
    CHECK(port.ready());
    const auto began = on.now();
    co_await on.computer.time().sleep_for(milliseconds(200));
    REQUIRE(asked.answer.has_value());
    CHECK(asked.answer->known());
    CHECK(asked.at - began <= pi::look_period);
    port.shutdown();
  }(one, usb));
}

TEST_CASE("pi computer: the late answer to a part's question gives the part its turn back") {
  desk one;
  pi::card_slot slot(one.computer);
  one.computer.run([](desk& on, pi::card_slot<computer_type>& card) -> task<void> {
    CHECK((co_await on.computer.temperature()).known());
    on.chip.mailbox.late = true;
    const ended how = end_of([&] { card.start(); });
    CHECK(how.code == errc::timed_out);
    on.chip.mailbox.answer_held();
    on.chip.mailbox.late = false;
    co_await on.computer.time().sleep_for(milliseconds(1));
    CHECK_EQ(end_of([&] { card.start(); }).words, "");
    card.shutdown();
  }(one, slot));
}

TEST_CASE("pi computer: a mailbox that never empties is left alone between two looks") {
  desk one;
  one.computer.run([](desk& on) -> task<void> {
    CHECK((co_await on.computer.temperature()).known());
    on.chip.mailbox.never_empty = true;
    on.chip.mailbox.to_arm.push_back(0x10); // which interrupts
    const auto reads = on.chip.mailbox.s.reads();
    co_await on.computer.time().sleep_for(seconds(1));
    const auto looks = on.chip.mailbox.s.reads() - reads;
    CHECK(looks > 0);
    CHECK(looks < 1000);
    on.chip.mailbox.never_empty = false;
    CHECK((co_await on.computer.temperature()).known());
  }(one));
}

TEST_CASE("pi computer: a part sits in the loop from its start to its shutdown, again and again") {
  desk one;
  usb::testing::keyboard_model keyboard;
  one.chip.usb.attach(&keyboard);
  pi::usb_port usb(one.computer);
  CHECK(one.computer.next_deadline() == time::instant::max());
  for (int again = 0; again < 12; ++again) { // more often than there are lines
    usb.start();
    CHECK(usb.ready());
    CHECK(usb.port().connected);
    usb.start(); // it keeps its place
    usb.shutdown();
    CHECK(!usb.ready());
  }
  {
    pi::usb_port other(one.computer); // the same socket for another object
    other.start();
    const auto [ended, why] = vtr::testing::panics_with([&] { usb.start(); });
    CHECK(ended);
    CHECK(why.contains("two parts for one device"));
  }
  usb.start();
  CHECK(usb.ready());
}

TEST_CASE("pi computer: what the start-up cannot do is said by whoever needs it") {
  sim::world world;
  sim_chip chip(world);
  chip.refuses_registers = true;
  const ended registers = end_of([&] { const computer_type none(chip); });
  CHECK_EQ(registers.words, describe(pi::start_up_error::no_registers));
  CHECK(registers.code == errc::unsupported);
  CHECK(registers.kind == thrown::invalid_argument);
  chip.refuses_registers = false;

  computer_type computer(chip);
  chip.unbound = pi::usb_interrupt;
  pi::usb_port usb(computer);
  const ended interrupt = end_of([&] { usb.start(); });
  CHECK_EQ(interrupt.words, describe(pi::start_up_error::no_interrupt));
  CHECK(interrupt.kind == thrown::invalid_argument);
  CHECK(!usb.ready());
  chip.unbound = {0xff, 0};
  usb.start();
  CHECK(usb.ready());
  CHECK_EQ(vtr::testing::error_text_fault(pi::start_up_error::no_registers,
                                          pi::start_up_error::no_screen),
           "");
}

TEST_CASE(
    "pi computer: a part on a plain board has no place in a loop, and is as large as it was") {
  CHECK(std::is_same_v<pi::seat_of<board_type>, pi::no_seat>);
  CHECK(std::is_same_v<pi::seat_of<computer_type>, pi::seat>);
  CHECK(sizeof(pi::usb_port<board_type>) < sizeof(pi::usb_port<computer_type>));
}

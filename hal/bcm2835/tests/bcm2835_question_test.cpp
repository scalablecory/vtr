// bcm2835::question over the mailbox model: a question that is asked again and again without
// holding the core. What it does when the firmware is silent for a while, answers late, answers
// twice, or answers nonsense, and when a blocking call takes its answer out of the mailbox.
#include <array>
#include <cstdint>
#include <span>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/bcm2835/question.hpp>
#include <vtr/bcm2835/testing/firmware_model.hpp>
#include <vtr/bcm2835/testing/models.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::bcm2835;
namespace m = vtr::bcm2835::testing;
using time::milliseconds;
using time::seconds;

namespace {

using heat_question = question<m::test_memory>;

// The firmware, the mailbox's driver with a buffer of its own, and one question for the heat,
// all in memory that the firmware sees.
struct rig {
  alignas(4096) static inline std::array<std::byte, 4096> ram{};
  m::mailbox_model hw;
  m::firmware_model vc;
  heat_question* heat;
  time::instant now = time::instant{} + seconds(100);

  rig() {
    ram = {};
    hw.ram = reinterpret_cast<std::uint8_t*>(ram.data());
    hw.ram_bus = 0xc0001000;
    hw.ram_size = ram.size();
    hw.firmware = [this](std::uint32_t* w, std::uint32_t n) { vc(w, n); };
    m::test_memory::base = hw.ram;
    m::test_memory::phys_base = 0x1000;
    heat = new (ram.data() + 1024) heat_question(tag::temperature, 0, 2, 0xc0000000);
  }
  ~rig() {
    CHECK_EQ(hw.s.faults(), 0u);
    heat->~heat_question();
  }
  firmware<m::bus, m::test_memory> fw() {
    return {hw.s.bus(), {reinterpret_cast<std::uint32_t*>(ram.data()), 16}, 0xc0000000};
  }
  // What a program does in a round. The rounds that ended the question.
  int round(auto& mailbox) {
    heat->send(mailbox, now);
    int ended = 0;
    while (const auto message = mailbox.take())
      if (*message == heat->message())
        ended += heat->look(now) ? 1 : 0;
    return ended + (heat->expire(now) ? 1 : 0);
  }
  void ask() { heat->ask(now); }
  [[nodiscard]] std::uint32_t degrees() const {
    return heat->answer() ? (*heat->answer())[1] / 1000 : 0;
  }
  [[nodiscard]] bool failed(firmware_error why) const {
    return !heat->answer() && heat->answer().error() == why;
  }
};

} // namespace

TEST_CASE("bcm2835 question: it is answered, again and again") {
  rig r;
  auto fw = r.fw();
  CHECK(!r.heat->asked());
  CHECK(r.failed(firmware_error::of(mailbox_error::no_answer))); // nobody asked yet
  for (std::uint32_t each = 1; each <= 20; ++each) {
    r.vc.temperature_mc = each * 1000;
    r.ask();
    CHECK(r.heat->asked());
    CHECK_EQ(r.round(fw.channel()), 1);
    CHECK(!r.heat->asked());
    CHECK_EQ(r.degrees(), each);
    CHECK_EQ(r.round(fw.channel()), 0); // nothing goes on by itself
    CHECK_EQ(r.hw.calls, each);
  }
}

TEST_CASE("bcm2835 question: the mailbox interrupts only while it is asked to and has a message") {
  rig r;
  auto fw = r.fw();
  r.ask();
  r.heat->send(fw.channel(), r.now);
  CHECK(!r.hw.interrupts());
  fw.channel().interrupt(true);
  CHECK(r.hw.interrupts());
  CHECK(fw.channel().take().has_value());
  CHECK(!r.hw.interrupts());
  r.hw.to_arm.push_back(0x10);
  CHECK(r.hw.interrupts());
  fw.channel().interrupt(false);
  CHECK(!r.hw.interrupts());
}

TEST_CASE("bcm2835 question: a firmware that lost it ends it after a second, and may come back") {
  rig r;
  auto fw = r.fw();
  r.hw.answer = false;
  for (int again = 0; again < 12; ++again) {
    r.ask();
    CHECK_EQ(r.round(fw.channel()), 0);
    r.now += mailbox_wait - milliseconds(1);
    CHECK_EQ(r.round(fw.channel()), 0);
    CHECK(r.heat->asked());
    r.now += milliseconds(1);
    CHECK_EQ(r.round(fw.channel()), 1);
    CHECK(r.failed(firmware_error::of(mailbox_error::no_answer)));
    r.now += seconds(5);
  }
  CHECK_EQ(r.hw.calls, 12u);
  r.hw.answer = true;
  r.vc.temperature_mc = 61'000;
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 1);
  CHECK_EQ(r.degrees(), 61u);
}

TEST_CASE("bcm2835 question: a firmware that stopped fills the mailbox, and that is said") {
  rig r;
  auto fw = r.fw();
  r.hw.stopped = true;
  constexpr std::size_t places = m::mailbox_model::places;
  for (std::size_t again = 0; again < 3 * places; ++again) {
    r.ask();
    CHECK_EQ(r.round(fw.channel()), 0);
    CHECK_EQ(r.heat->sent(), again < places);
    r.now += mailbox_wait;
    CHECK_EQ(r.round(fw.channel()), 1);
    CHECK(r.failed(
        firmware_error::of(again < places ? mailbox_error::no_answer : mailbox_error::busy)));
    r.now += seconds(5);
  }
  CHECK_EQ(r.hw.unread.size(), places);
  CHECK(r.heat->out(r.now));
  r.vc.temperature_mc = 61'000;
  r.hw.go_on(); // and answers all of them
  r.ask();
  while (r.heat->asked()) {
    (void)r.round(fw.channel());
    r.now += milliseconds(100);
  }
  CHECK_EQ(r.degrees(), 61u);
  CHECK(!r.heat->out(r.now));
}

TEST_CASE("bcm2835 question: a firmware that refuses it ends it at once, each time, and the next "
          "request is a new one") {
  rig r;
  auto fw = r.fw();
  for (int again = 0; again < 20; ++again) {
    r.hw.refuse = true;
    r.ask();
    CHECK_EQ(r.round(fw.channel()), 1);
    CHECK(r.failed(firmware_error::of(property_error::not_answered)));
    CHECK(!r.heat->out(r.now));
  }
  r.hw.refuse = false;
  std::uint32_t code = ~0u;
  r.hw.firmware = [&](std::uint32_t* w, std::uint32_t n) {
    code = w[1];
    r.vc(w, n);
  };
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 1);
  CHECK_EQ(code, property_buffer::request);
  CHECK_EQ(r.degrees(), 47u);
}

TEST_CASE("bcm2835 question: an answer whose message is lost is found at the end of its second, or "
          "before the next question") {
  rig r;
  auto fw = r.fw();
  r.hw.lose_messages = 1;
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 0);
  r.now += mailbox_wait;
  CHECK_EQ(r.round(fw.channel()), 1);
  CHECK_EQ(r.degrees(), 47u);
  // Late, refused, and its message is lost too: the buffer is written anew.
  r.hw.late = true;
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 0);
  r.now += mailbox_wait;
  CHECK_EQ(r.round(fw.channel()), 1);
  r.hw.refuse = true;
  r.hw.lose_messages = 1;
  r.hw.answer_held();
  r.hw.late = r.hw.refuse = false;
  std::uint32_t code = ~0u;
  r.hw.firmware = [&](std::uint32_t* w, std::uint32_t n) {
    code = w[1];
    r.vc(w, n);
  };
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 1);
  CHECK_EQ(code, property_buffer::request);
  CHECK_EQ(r.degrees(), 47u);
}

TEST_CASE("bcm2835 question: an answer that comes late gives the buffer back, and is not used") {
  rig r;
  auto fw = r.fw();
  r.hw.late = true;
  r.vc.temperature_mc = 40'000;
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 0);
  r.now += mailbox_wait;
  CHECK_EQ(r.round(fw.channel()), 1);
  r.now += seconds(1);
  r.hw.answer_held();
  CHECK_EQ(r.round(fw.channel()), 0); // nobody asks
  CHECK(r.failed(firmware_error::of(mailbox_error::no_answer)));
  // The next one is a new request, sent at once, and not the old answer.
  r.hw.late = false;
  r.vc.temperature_mc = 50'000;
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 1);
  CHECK_EQ(r.degrees(), 50u);
}

TEST_CASE(
    "bcm2835 question: while a copy may still be answered, the request is not written again") {
  rig one;
  auto fw = one.fw();
  one.hw.late = true;
  const unsigned before = m::test_memory::cleans;
  for (int again = 0; again < 3; ++again) { // three copies are out
    one.ask();
    (void)one.round(fw.channel());
    one.now += again < 2 ? mailbox_wait : milliseconds(10);
    (void)one.round(fw.channel());
  }
  CHECK_EQ(one.hw.held.size(), 3u);
  const unsigned cleans = m::test_memory::cleans;
  CHECK_EQ(cleans, before + 1); // written once
  one.vc.temperature_mc = 45'000;
  one.hw.answer_held(1);
  CHECK_EQ(one.round(fw.channel()), 1);
  CHECK_EQ(one.degrees(), 45u);
  // Two are left: the next question waits, for a second after that answer.
  const time::instant answered = one.now;
  one.now += milliseconds(100);
  one.ask();
  CHECK(one.heat->begins() == answered + mailbox_wait);
  CHECK_EQ(one.round(fw.channel()), 0);
  CHECK_EQ(m::test_memory::cleans, cleans);
  CHECK_EQ(one.hw.held.size(), 2u);
  one.hw.answer_held();
  CHECK_EQ(one.round(fw.channel()), 0); // they are answers to the old request
  CHECK(one.heat->asked());
  one.now = answered + mailbox_wait;
  CHECK_EQ(one.round(fw.channel()), 0);
  CHECK_EQ(m::test_memory::cleans, cleans + 1);
  CHECK_EQ(one.hw.held.size(), 1u);
  one.vc.temperature_mc = 46'000;
  one.now += mailbox_wait - milliseconds(1); // it has its whole second from there
  one.hw.answer_held();
  CHECK_EQ(one.round(fw.channel()), 1);
  CHECK_EQ(one.degrees(), 46u);
  // That was one copy with one answer: nothing waits any more.
  one.ask();
  CHECK(one.heat->begins() == one.now);
}

TEST_CASE("bcm2835 question: its message without an answer in the buffer is no answer") {
  rig r;
  auto fw = r.fw();
  r.hw.answer = false;
  r.hw.foreign_before = {r.heat->message()};
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 0);
  CHECK(r.heat->asked());
  r.now += mailbox_wait;
  CHECK_EQ(r.round(fw.channel()), 1);
  CHECK(r.failed(firmware_error::of(mailbox_error::no_answer)));
}

TEST_CASE("bcm2835 question: each bad answer ends it with its reason, and the next one is good") {
  rig r;
  auto fw = r.fw();
  r.vc.unknown_tags = true;
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 1);
  CHECK(r.failed(firmware_error::of(property_error::tag_unanswered)));
  r.vc.unknown_tags = false;
  r.vc.short_answer = true;
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 1);
  CHECK(r.failed(firmware_error::of(property_error::short_value)));
  r.vc.short_answer = false;
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 1);
  CHECK_EQ(r.degrees(), 47u);
}

TEST_CASE("bcm2835 question: a mailbox that stays full ends it as busy, and nothing was sent") {
  rig r;
  auto fw = r.fw();
  r.hw.busy_reads = 1000;
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 0);
  CHECK(!r.heat->sent());
  r.now += mailbox_wait;
  CHECK_EQ(r.round(fw.channel()), 1);
  CHECK(r.failed(firmware_error::of(mailbox_error::busy)));
  CHECK_EQ(r.hw.calls, 0u);
  r.hw.busy_reads = 0;
  r.ask();
  CHECK_EQ(r.round(fw.channel()), 1);
  CHECK_EQ(r.degrees(), 47u);
}

TEST_CASE("bcm2835 question: an answer that a blocking call dropped is found in the buffer") {
  rig r;
  auto fw = r.fw();
  r.ask();
  r.heat->send(fw.channel(), r.now);
  const auto dropped = fw.channel().foreign();
  CHECK(fw.board_revision().has_value());
  CHECK_EQ(fw.channel().foreign(), dropped + 1);
  CHECK(!fw.channel().take().has_value());
  CHECK(r.heat->look(r.now));
  CHECK_EQ(r.degrees(), 47u);
}

TEST_CASE("bcm2835 mailbox: the late answer to a blocking call is taken as that, not given out") {
  rig r;
  auto fw = r.fw();
  r.hw.late = true;
  CHECK(!fw.board_revision());
  CHECK(fw.channel().abandoned());
  r.ask();
  r.heat->send(fw.channel(), r.now);
  r.hw.answer_held();
  CHECK_EQ(r.hw.to_arm.size(), 2u);
  const auto message = fw.channel().take();
  CHECK(message == r.heat->message());
  CHECK(!fw.channel().abandoned()); // its buffer is its own again
  r.hw.late = false;
  CHECK(fw.board_revision().has_value());
}

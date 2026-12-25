// pi::board: where the chip has things, which board it takes, and each way in which the firmware
// can fail to answer, with its words.
#include "bench.hpp"

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <type_traits>
#include <vtr/bcm2835/intc.hpp>
#include <vtr/testing/error_texts.hpp>

using namespace pi_tests;
namespace pi = vtr::raspberry_pi;
using bcm2835::firmware_error;
using bcm2835::firmware_refusal;
using bcm2835::mailbox_error;
using bcm2835::property_error;

namespace {

// A Pi whose firmware says `revision`, and how check() ends on it.
struct pi_of {
  explicit pi_of(std::uint32_t revision) { chip.firmware.revision = revision; }
  ended check() {
    return end_of([this] { (void)board.check(); });
  }
  sim::world world{};
  sim::virtual_clock clock{world};
  sim_chip chip{world};
  board_type board{pi::pi3, clock, chip.board()};
};

} // namespace

TEST_CASE("pi board: the registers, the memory and the interrupts of a Raspberry Pi 3") {
  // The devicetree of the BCM2837: ranges, dma-ranges, and the two interrupts.
  CHECK_EQ(pi::pi3.registers, 0x3f00'0000u);
  pi::mapped_chip<pi::testing::memory> chip(pi::pi3);
  CHECK(std::is_same_v<decltype(chip.at(0)), regs::mmio_bus<>>);
  static volatile std::uint32_t words[4] = {0, 0x1111, 0x2222, 0x3333};
  pi::model here = pi::pi3;
  here.registers = reinterpret_cast<std::uintptr_t>(words);
  const pi::mapped_chip<pi::testing::memory> mapped(here);
  CHECK_EQ(mapped.at(4).read<std::uint32_t>(4), 0x2222u);
  alignas(4096) static std::array<std::byte, 4096> page{};
  const auto seen = chip.dma().map_static(std::span(page).subspan(64, 16));
  REQUIRE(seen.has_value());
  CHECK_EQ(seen->value, 0xc000'0000u + pi::testing::memory::first + 64);
  CHECK_EQ(chip.dma().bounds().size, std::uint64_t{1} << 30);
  CHECK_EQ(bcm2835::line(pi::usb_interrupt.bank, pi::usb_interrupt.number), 41u);
  CHECK_EQ(bcm2835::line(pi::card_interrupt.bank, pi::card_interrupt.number), 94u);
}

TEST_CASE("pi board: the boards with the chip of a Raspberry Pi 3 are taken") {
  for (const std::uint32_t revision : {0xa02082u, 0xa020d3u, 0x9020e0u, 0x902120u, 0xa22042u}) {
    pi_of one(revision);
    CHECK_EQ(one.check().words, "");
    CHECK_EQ(one.board.check().code, revision);
    CHECK_EQ(one.chip.mailbox.calls, 1u); // it is asked once
  }
}

TEST_CASE("pi board: a board with another chip is refused by its name, every time") {
  struct row {
    std::uint32_t revision;
    const char* words;
  };
  const row rows[] = {
      {0xc03111, "the program was made for another board: this one is a Raspberry Pi 4 Model B"},
      {0xd04170, "the program was made for another board: this one is a Raspberry Pi 5"},
      {0x9000c1, "the program was made for another board: this one is a Raspberry Pi Zero W"},
      {0x000010, "the program was made for another board: this one is a Raspberry Pi Model B+"},
      {0xa04ff0, "the program was made for another board, and does not know this one"},
      {0x000000, "the program was made for another board, and does not know this one"},
  };
  for (const row& r : rows) {
    pi_of one(r.revision);
    for (int again = 0; again < 2; ++again) {
      const ended how = one.check();
      CHECK_EQ(how.words, r.words);
      CHECK(how.code == errc::unsupported);
      CHECK(how.kind == thrown::invalid_argument);
    }
  }
}

TEST_CASE("pi board: a firmware that does not answer ends the wait where the clock stands still") {
  pi_of one(0xa02082);
  one.chip.mailbox.answer = false;
  const ended how = one.check();
  CHECK_EQ(how.words, bcm2835::describe(mailbox_error::no_answer));
  CHECK(how.code == errc::timed_out);
  CHECK(how.kind == thrown::io_failure);
}

TEST_CASE("pi board: an answer without the board's number is not believed, and asked for again") {
  struct row {
    void (*fault)(bcm2835::testing::firmware_model&, bool on);
    property_error why;
    errc code;
    thrown kind;
  };
  const row rows[] = {
      {[](auto& firmware, bool on) { firmware.unknown_tags = on; }, property_error::tag_unanswered,
       errc::unsupported, thrown::invalid_argument},
      {[](auto& firmware, bool on) { firmware.short_answer = on; }, property_error::short_value,
       errc::io_failure, thrown::io_failure},
  };
  for (const row& r : rows) {
    pi_of one(0xa02082);
    r.fault(one.chip.firmware, true);
    const ended how = one.check();
    CHECK_EQ(how.words, bcm2835::describe(r.why));
    CHECK(how.code == r.code);
    CHECK(how.kind == r.kind);
    r.fault(one.chip.firmware, false);
    CHECK_EQ(one.check().words, "");
  }
}

TEST_CASE("pi board: the question to the firmware is written to memory, and the answer read anew") {
  pi_of one(0xa02082);
  const unsigned cleans = pi::testing::memory::cleans, reads = pi::testing::memory::invalidates;
  CHECK_EQ(one.check().words, "");
  CHECK_EQ(pi::testing::memory::cleans - cleans, 1u);
  CHECK_EQ(pi::testing::memory::invalidates - reads, 1u);
}

TEST_CASE("pi board: each error of the firmware keeps its words, and has a code") {
  const auto code = [](auto why) { return pi::to_errc(pi::as_failure(firmware_error::of(why))); };
  const auto words = [](auto why) {
    const pi::firmware_failure carried = pi::as_failure(firmware_error::of(why));
    return std::string(pi::domain_of(carried).describe(static_cast<std::uint16_t>(carried)));
  };
  for (const auto why : {mailbox_error::busy, mailbox_error::no_answer, mailbox_error::abandoned}) {
    CHECK(code(why) == errc::timed_out);
    CHECK_EQ(words(why), bcm2835::describe(why));
  }
  CHECK(code(mailbox_error::misaligned) == errc::unsupported);
  for (const auto why :
       {property_error::no_room, property_error::not_answered, property_error::bad_layout,
        property_error::no_tag, property_error::short_value}) {
    CHECK(code(why) == errc::io_failure);
    CHECK_EQ(words(why), bcm2835::describe(why));
  }
  CHECK(code(property_error::tag_unanswered) == errc::unsupported);
  for (const auto why : {firmware_refusal::invalid_argument, firmware_refusal::no_device,
                         firmware_refusal::not_changed}) {
    CHECK(code(why) == errc::unsupported);
    CHECK_EQ(words(why), bcm2835::describe(why));
  }
  CHECK(code(firmware_refusal::bad_answer) == errc::io_failure);
}

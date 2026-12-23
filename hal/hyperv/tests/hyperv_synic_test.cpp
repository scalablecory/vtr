// The SynIC and the synthetic timer against the model of hypervisor_model.hpp.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
#include <vtr/hyperv/synic.hpp>
#include <vtr/hyperv/testing/hypervisor_model.hpp>
#include <vtr/hyperv/timer.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using hyperv::error;
using hyperv::privilege;
namespace model = hyperv::testing;

namespace {

constexpr hyperv::features everything{~std::uint64_t{0}, true};
constexpr hyperv::features by_message{~std::uint64_t{0}, false};

constexpr hyperv::features without(privilege p) {
  return {~std::uint64_t{0} & ~static_cast<std::uint64_t>(p), true};
}

struct fixture {
  model::hypervisor host;
  std::unique_ptr<hyperv::page> messages = std::make_unique<hyperv::page>();
  std::unique_ptr<hyperv::page> events = std::make_unique<hyperv::page>();
  hyperv::basic_synic<model::access> make() {
    return {everything, *messages, *events, model::access{&host}};
  }
};

} // namespace

TEST_CASE("the SynIC starts with every source masked and its pages cleared") {
  fixture f;
  // As a firmware driver may leave it: on, with a source open and pages of its own.
  f.host.source(2) = 1ull << 40 | 0x30;
  f.host.at(model::reg::synic_control) = 0xf0 | 1;
  std::memset(f.messages.get(), 0xff, 4096);
  std::memset(f.events.get(), 0xff, 4096);
  {
    const auto synic = f.make();
    for (unsigned s = 0; s < 16; ++s) {
      CHECK(f.host.source(s) & (1u << 16));
      CHECK(f.host.source(s) & (1ull << 40)); // a reserved bit, kept
    }
    CHECK_EQ(f.host.at(model::reg::message_page), hyperv::address_of(*f.messages) | 0xa00 | 1);
    CHECK_EQ(f.host.at(model::reg::event_page), hyperv::address_of(*f.events) | 0xa00 | 1);
    CHECK_EQ(f.host.at(model::reg::synic_control), 0xf1u);
    const auto zero = [](std::byte b) { return b == std::byte{0}; };
    CHECK(std::ranges::all_of(f.messages->bytes, zero));
    CHECK(std::ranges::all_of(f.events->bytes, zero));
  }
  CHECK_EQ(f.host.at(model::reg::synic_control), 0xf0u);
  CHECK_EQ(f.host.at(model::reg::message_page), 0xa00u);
  CHECK_EQ(f.host.at(model::reg::event_page), 0xa00u);
  CHECK_EQ(f.host.faults, 0);
}

TEST_CASE("without the SynIC no register is touched") {
  fixture f;
  bool refused = false;
  try {
    const hyperv::basic_synic synic(without(privilege::synic), *f.messages, *f.events,
                                    model::access{&f.host});
  } catch (const invalid_argument& e) {
    refused = e.is(error::no_synic);
  }
  CHECK(refused);
  CHECK(f.host.writes.empty());
}

TEST_CASE("an enabled source interrupts at its vector, a masked one does not") {
  fixture f;
  auto synic = f.make();
  f.host.post(3, 7, 4, std::byte{1});
  CHECK(f.host.interrupts.empty());
  CHECK(synic.take(3).has_value());
  synic.enable_source(3, 0x35);
  f.host.post(3, 7, 4, std::byte{1});
  REQUIRE(f.host.interrupts.size() == 1);
  CHECK_EQ(f.host.interrupts[0], 0x35u);
  synic.mask_source(3);
  CHECK(synic.take(3).has_value());
  f.host.post(3, 7, 4, std::byte{1});
  CHECK_EQ(f.host.interrupts.size(), 1u);
  CHECK_EQ(f.host.faults, 0);
}

TEST_CASE("a source past the sixteenth, or a vector the hypervisor refuses, panics") {
  CHECK(testing::panics([] {
    fixture f;
    auto synic = f.make();
    synic.enable_source(16, 0x30);
  }));
  CHECK(testing::panics([] {
    fixture f;
    auto synic = f.make();
    synic.enable_source(1, 15);
  }));
}

TEST_CASE("a message is taken once, with its type, origin and payload") {
  fixture f;
  auto synic = f.make();
  CHECK(!synic.take(2));
  f.host.post(2, 9, 240, std::byte{0x6b});
  CHECK(!synic.take(1)); // another source's slot
  const auto got = synic.take(2);
  REQUIRE(got.has_value());
  CHECK_EQ(got->type, 9u);
  CHECK_EQ(got->origin, 77u);
  REQUIRE(got->payload().size() == 240);
  CHECK(got->payload()[0] == std::byte{0x6b});
  CHECK(got->payload()[239] == std::byte{0x6b});
  CHECK(!synic.take(2));
}

TEST_CASE("the host is told of a freed slot only when it found it full") {
  fixture f;
  auto synic = f.make();
  synic.enable_source(2, 0x32);
  const auto told = [&] { return std::ranges::count(f.host.writes, model::reg::end_of_message); };
  f.host.post(2, 1, 0, std::byte{0});
  CHECK(synic.take(2).has_value());
  CHECK_EQ(told(), 0);
  f.host.post(2, 1, 0, std::byte{0});
  f.host.post(2, 2, 0, std::byte{0});
  f.host.post(2, 3, 0, std::byte{0});
  for (std::uint32_t type = 1; type <= 3; ++type) {
    const auto got = synic.take(2);
    REQUIRE(got.has_value());
    CHECK_EQ(got->type, type);
  }
  CHECK_EQ(told(), 2);
  CHECK_EQ(f.host.interrupts.size(), 4u);
}

TEST_CASE("a message with an impossible size is dropped and counted, and the next one comes") {
  fixture f;
  auto synic = f.make();
  f.host.post(2, 1, 241, std::byte{0});
  f.host.post(2, 5, 1, std::byte{0});
  CHECK(!synic.take(2));
  CHECK_EQ(synic.malformed(), 1u);
  const auto next = synic.take(2);
  REQUIRE(next.has_value());
  CHECK_EQ(next->type, 5u);
}

TEST_CASE("decoding reads only the payload the header names") {
  std::array<std::byte, 256> slot{};
  slot[0] = std::byte{1};
  slot[4] = std::byte{2};
  slot[17] = std::byte{0xcc};
  slot[18] = std::byte{0xdd};
  const auto got = hyperv::decode_message(slot);
  REQUIRE(got.has_value());
  CHECK_EQ(got->payload().size(), 2u);
  CHECK(got->bytes[1] == std::byte{0xcc});
  CHECK(got->bytes[2] == std::byte{0});
  slot[0] = std::byte{0};
  CHECK(!hyperv::decode_message(slot));
}

TEST_CASE("event flags are reported once each, lowest first, per source") {
  fixture f;
  auto synic = f.make();
  for (const unsigned flag : {2047u, 0u, 64u, 63u})
    f.host.set_event(4, flag);
  f.host.set_event(5, 9);
  std::vector<unsigned> seen;
  const auto note = [&](unsigned flag) noexcept { seen.push_back(flag); };
  synic.take_events(4, note);
  CHECK(seen == (std::vector<unsigned>{0, 63, 64, 2047}));
  seen.clear();
  synic.take_events(4, note);
  CHECK(seen.empty());
  synic.take_events(5, note);
  CHECK(seen == (std::vector<unsigned>{9}));
}

TEST_CASE("the virtual processor index needs its privilege") {
  model::hypervisor host;
  host.at(model::reg::vp_index) = 3;
  CHECK_EQ(hyperv::vp_index(everything, model::access{&host}), 3u);
  bool refused = false;
  try {
    (void)hyperv::vp_index(without(privilege::vp_index), model::access{&host});
  } catch (const invalid_argument& e) {
    refused = e.is(error::no_vp_index);
  }
  CHECK(refused);
}

TEST_CASE("a timer count is never before its deadline, nor a whole tick after it") {
  for (const std::int64_t ns :
       {101ll, 199ll, 200ll, 201ll, 1'000'000'001ll, 9223372036854775807ll}) {
    const std::uint64_t count = hyperv::timer_count(time::instant{ns});
    CHECK(count * 100 >= static_cast<std::uint64_t>(ns));
    CHECK(count * 100 - static_cast<std::uint64_t>(ns) < 100);
  }
  for (const std::int64_t ns : {std::int64_t{-9223372036854775807ll - 1}, std::int64_t{-5},
                                std::int64_t{0}, std::int64_t{1}, std::int64_t{100}})
    CHECK_EQ(hyperv::timer_count(time::instant{ns}), 1u);
}

TEST_CASE("a direct timer asserts its vector once, when its count is reached") {
  model::hypervisor host;
  hyperv::basic_one_shot_timer timer(everything, 0x20, model::access{&host});
  host.advance_to(50);
  CHECK(host.interrupts.empty());
  timer.arm(100);
  host.advance_to(99);
  CHECK(host.interrupts.empty());
  host.advance_to(100);
  host.advance_to(1000);
  REQUIRE(host.interrupts.size() == 1);
  CHECK_EQ(host.interrupts[0], 0x20u);
  timer.arm(1); // past: at once, without another configuration write
  CHECK_EQ(host.interrupts.size(), 2u);
}

TEST_CASE("without direct mode the timer posts a message to its source") {
  fixture f;
  auto synic = f.make();
  synic.enable_source(hyperv::timer_source, 0x20);
  hyperv::basic_one_shot_timer timer(by_message, 0x20, model::access{&f.host});
  timer.arm(100);
  f.host.advance_to(100);
  REQUIRE(f.host.interrupts.size() == 1);
  const auto got = synic.take(hyperv::timer_source);
  REQUIRE(got.has_value());
  CHECK_EQ(got->type, hyperv::timer_expired_message);
}

TEST_CASE("a destroyed timer does not expire") {
  model::hypervisor host;
  {
    hyperv::basic_one_shot_timer timer(everything, 0x20, model::access{&host});
    timer.arm(100);
  }
  host.advance_to(200);
  CHECK(host.interrupts.empty());
  bool refused = false;
  host.writes.clear();
  try {
    const hyperv::basic_one_shot_timer timer(without(privilege::synthetic_timers), 0x20,
                                             model::access{&host});
  } catch (const invalid_argument& e) {
    refused = e.is(error::no_synthetic_timers);
  }
  CHECK(refused);
  CHECK(host.writes.empty());
}

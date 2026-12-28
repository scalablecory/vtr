// bcm2835 firmware property calls of phase 13f against the firmware model
// (firmware_model.hpp) through the mailbox model: board serial and OTP, clocks and power
// domains the firmware owns, temperature and throttling, and the framebuffer; every answer
// the model can give that the driver must refuse.
#include <string_view>
#include <utility>
#include <vtr/bcm2835/firmware.hpp>
#include <vtr/bcm2835/framebuffer.hpp>
#include <vtr/bcm2835/revision.hpp>
#include <vtr/bcm2835/testing/firmware_model.hpp>
#include <vtr/bcm2835/testing/models.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::bcm2835;
namespace m = vtr::bcm2835::testing;

TEST_CASE("firmware: each error has a text, and an answer's error that of what went wrong") {
  using vtr::testing::error_text_fault;
  CHECK_EQ(error_text_fault(mailbox_error::misaligned, mailbox_error::abandoned), "");
  CHECK_EQ(error_text_fault(property_error::no_room, property_error::short_value), "");
  CHECK_EQ(error_text_fault(firmware_refusal::invalid_argument, firmware_refusal::bad_answer), "");
  CHECK_EQ(error_text_fault(fb_error::invalid_argument, fb_error::overlaps_registers), "");

  const std::string_view silent = describe(mailbox_error::no_answer);
  const std::string_view unknown = describe(property_error::tag_unanswered);
  const std::string_view nothing = describe(firmware_refusal::no_device);
  CHECK_EQ(describe(firmware_error::of(mailbox_error::no_answer)), silent);
  CHECK_EQ(describe(firmware_error::of(property_error::tag_unanswered)), unknown);
  CHECK_EQ(describe(firmware_error::of(firmware_refusal::no_device)), nothing);

  fb_failure screen{fb_error::firmware, firmware_error::of(mailbox_error::no_answer)};
  CHECK_EQ(describe(screen), silent);
  screen.what = fb_error::no_memory;
  CHECK_EQ(describe(screen), std::string_view(describe(fb_error::no_memory)));
}

namespace {
struct rig {
  alignas(64) std::array<std::uint8_t, 4096> ram{};
  m::mailbox_model hw;
  m::firmware_model vc;
  std::span<std::uint32_t> buffer;
  rig() {
    hw.ram = ram.data();
    hw.ram_bus = 0xc0001000;
    hw.ram_size = ram.size();
    hw.firmware = [this](std::uint32_t* w, std::uint32_t n) { vc(w, n); };
    m::test_memory::base = ram.data();
    m::test_memory::phys_base = 0x1000;
    m::test_memory::cleans = m::test_memory::invalidates = 0;
    buffer = {reinterpret_cast<std::uint32_t*>(ram.data()), ram.size() / 4};
  }
  firmware<m::bus, m::test_memory> fw() { return {hw.s.bus(), buffer, 0xc0000000}; }
};
firmware_error refused(firmware_refusal r) { return firmware_error::of(r); }
firmware_error prop(property_error e) { return firmware_error::of(e); }
} // namespace

// --- the board ------------------------------------------------------------------------------

TEST_CASE("bcm2835 firmware: the board's revision, serial and model") {
  rig r;
  auto fw = r.fw();
  const auto rev = fw.board_revision();
  REQUIRE(rev.has_value());
  const auto b = decode_revision(*rev);
  CHECK(b.type == board_type::pi3_b);
  CHECK(b.soc == soc::bcm2837);
  CHECK_EQ(*fw.board_serial(), 0x00000000c0ffee42ull);
  CHECK_EQ(*fw.board_model(), 0u);
  CHECK_EQ(r.hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 firmware: customer OTP rows, and the rows it refuses before asking") {
  rig r;
  auto fw = r.fw();
  for (std::uint32_t i = 0; i < 8; ++i)
    r.vc.otp[i] = 0x1000u + i;
  std::array<std::uint32_t, 8> all{};
  REQUIRE(fw.customer_otp(0, all).has_value());
  CHECK_EQ(all[0], 0x1000u);
  CHECK_EQ(all[7], 0x1007u);
  std::array<std::uint32_t, 2> two{};
  REQUIRE(fw.customer_otp(6, two).has_value());
  CHECK_EQ(two[0], 0x1006u);
  CHECK_EQ(two[1], 0x1007u);
  const auto messages = r.vc.messages;
  std::array<std::uint32_t, 3> three{};
  CHECK(fw.customer_otp(6, three).error() == refused(firmware_refusal::invalid_argument));
  CHECK(fw.customer_otp(8, two).error() == refused(firmware_refusal::invalid_argument));
  CHECK(fw.customer_otp(0, std::span<std::uint32_t>{}).error() ==
        refused(firmware_refusal::invalid_argument));
  CHECK_EQ(r.vc.messages, messages); // nothing sent
  r.vc.wrong_id = true;              // the answer's first row is not the one asked for
  CHECK(fw.customer_otp(0, two).error() == refused(firmware_refusal::bad_answer));
  r.vc.wrong_id = false;
  r.vc.short_answer = true;
  CHECK(fw.customer_otp(0, two).error() == prop(property_error::short_value));
}

TEST_CASE("bcm2835 firmware: a firmware that knows none of the tags") {
  rig r;
  auto fw = r.fw();
  r.vc.unknown_tags = true;
  const auto unanswered = prop(property_error::tag_unanswered);
  CHECK(fw.board_serial().error() == unanswered);
  CHECK(fw.power_state(power_device::usb_hcd).error() == unanswered);
  CHECK(fw.set_power_domain(power_device::usb_hcd, true).error() == unanswered);
  CHECK(fw.clock_state(clock_id::arm).error() == unanswered);
  CHECK(fw.set_clock_rate(clock_id::arm, 1).error() == unanswered);
  CHECK(fw.max_temperature().error() == unanswered);
  CHECK(fw.throttled().error() == unanswered);
}

// --- clocks ---------------------------------------------------------------------------------

TEST_CASE("bcm2835 firmware: clock rates, ranges and state") {
  rig r;
  auto fw = r.fw();
  CHECK_EQ(*fw.clock_rate(clock_id::arm), 600'000'000u);
  CHECK_EQ(*fw.max_clock_rate(clock_id::arm), 1'200'000'000u);
  CHECK_EQ(*fw.min_clock_rate(clock_id::arm), 600'000'000u);
  CHECK_EQ(*fw.measured_clock_rate(clock_id::core), 250'000'000u);
  const auto s = fw.clock_state(clock_id::uart);
  REQUIRE(s.has_value());
  CHECK(s->on);
  CHECK(s->exists);
  // A clock the firmware does not have: rate 0 (the get calls), no_device (the state).
  CHECK_EQ(*fw.clock_rate(clock_id::hevc), 0u);
  const auto none = fw.clock_state(clock_id::hevc);
  REQUIRE(none.has_value());
  CHECK(!none->exists);
  CHECK_EQ(r.hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 firmware: setting a clock's rate returns what the firmware set") {
  rig r;
  auto fw = r.fw();
  CHECK_EQ(*fw.set_clock_rate(clock_id::arm, 1'000'000'000), 1'000'000'000u);
  CHECK_EQ(*fw.clock_rate(clock_id::arm), 1'000'000'000u);
  CHECK_EQ(*fw.set_clock_rate(clock_id::arm, 2'000'000'000), 1'200'000'000u); // clamped
  CHECK_EQ(*fw.set_clock_rate(clock_id::arm, 1, true), 600'000'000u);
  CHECK(fw.set_clock_rate(clock_id::hevc, 1'000'000).error() ==
        refused(firmware_refusal::no_device));
}

TEST_CASE("bcm2835 firmware: turning a clock on and off; one it lacks is refused") {
  rig r;
  auto fw = r.fw();
  REQUIRE(fw.set_clock_state(clock_id::pwm, false).has_value());
  CHECK(!r.vc.clocks[clock_id::pwm].on);
  CHECK_EQ(*fw.clock_rate(clock_id::pwm), 0u); // off: the firmware answers 0
  REQUIRE(fw.set_clock_state(clock_id::pwm, true).has_value());
  CHECK(r.vc.clocks[clock_id::pwm].on);
  CHECK(fw.set_clock_state(clock_id::hevc, true).error() == refused(firmware_refusal::no_device));
}

TEST_CASE("bcm2835 firmware: an answer naming another clock or device is refused") {
  rig r;
  auto fw = r.fw();
  r.vc.wrong_id = true;
  const auto bad = refused(firmware_refusal::bad_answer);
  CHECK(fw.clock_rate(clock_id::arm).error() == bad);
  CHECK(fw.max_clock_rate(clock_id::arm).error() == bad);
  CHECK(fw.min_clock_rate(clock_id::arm).error() == bad);
  CHECK(fw.set_clock_rate(clock_id::arm, 700'000'000).error() == bad);
  CHECK(fw.clock_state(clock_id::arm).error() == bad);
  CHECK(fw.set_clock_state(clock_id::arm, true).error() == bad);
  CHECK(fw.power_state(power_device::sd_card).error() == bad);
  CHECK(fw.set_power_domain(power_device::sd_card, true).error() == bad);
  CHECK(fw.power_timing(power_device::sd_card).error() == bad);
  CHECK(fw.temperature().error() == bad);
  CHECK(fw.max_temperature().error() == bad);
}

// --- power domains --------------------------------------------------------------------------

TEST_CASE("bcm2835 firmware: power domains on and off, with their state read back") {
  rig r;
  auto fw = r.fw();
  const auto before = fw.power_state(power_device::usb_hcd);
  REQUIRE(before.has_value());
  CHECK(!before->on);
  CHECK(before->exists);
  REQUIRE(fw.set_power_domain(power_device::usb_hcd, true).has_value());
  CHECK(r.vc.domains[power_device::usb_hcd].on);
  CHECK(fw.power_state(power_device::usb_hcd)->on);
  REQUIRE(fw.set_power_domain(power_device::usb_hcd, false).has_value());
  CHECK(!fw.power_state(power_device::usb_hcd)->on);
  CHECK_EQ(*fw.power_timing(power_device::i2c1), 1500u);
  CHECK_EQ(r.hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 firmware: a domain it lacks, or one that does not change, is refused") {
  rig r;
  auto fw = r.fw();
  CHECK(fw.set_power_domain(9, true).error() == refused(firmware_refusal::no_device));
  CHECK(!fw.power_state(9)->exists);
  r.vc.stuck_power = true;
  CHECK(fw.set_power_domain(power_device::sd_card, true).error() ==
        refused(firmware_refusal::not_changed));
  // The raw form reports the state word as it came.
  CHECK_EQ(*fw.set_power(power_device::sd_card, true), 0u);
}

// --- temperature and throttling ------------------------------------------------------------

TEST_CASE("bcm2835 firmware: temperature, its limit, and the throttling state") {
  rig r;
  auto fw = r.fw();
  CHECK_EQ(*fw.temperature(), 47'234u);
  CHECK_EQ(*fw.max_temperature(), 85'000u);
  const auto quiet = fw.throttled();
  REQUIRE(quiet.has_value());
  CHECK(!quiet->any());
  r.vc.throttle_now = throttle_state::under_voltage_bit | throttle_state::throttled_bit;
  r.vc.throttle_sticky = (throttle_state::under_voltage_bit | throttle_state::soft_limit_bit |
                          throttle_state::throttled_bit)
                         << throttle_state::occurred_shift;
  const auto t = fw.throttled();
  REQUIRE(t.has_value());
  CHECK(t->under_voltage());
  CHECK(t->throttled());
  CHECK(!t->arm_capped());
  CHECK(!t->soft_temperature_limit());
  CHECK_EQ(t->occurred(), 0xdu);
  CHECK(t->any());
  // Reading with a clear mask returns the sticky bits, then clears those asked.
  const auto c = fw.throttled(throttle_state::soft_limit_bit);
  CHECK_EQ(c->occurred(), 0xdu);
  CHECK_EQ(fw.throttled()->occurred(), 0x5u);
  (void)fw.throttled(0xffff);
  r.vc.throttle_now = 0;
  CHECK(!fw.throttled()->any());
  r.vc.short_answer = true;
  CHECK(fw.temperature().error() == prop(property_error::short_value));
}

TEST_CASE("bcm2835 firmware: a longer buffer for one request, and none while one is unanswered") {
  rig r;
  firmware<m::bus, m::test_memory> fw(r.hw.s.bus(), r.buffer.first(16), 0xc0000000);
  constexpr fb_window anywhere{.arm_memory_end = 0x3c000000, .peripherals = 0x3f000000};
  const fb_request small{.width = 640, .height = 480};
  CHECK(allocate_framebuffer(fw, small, anywhere).error().firmware ==
        prop(property_error::no_room));
  const auto before = fw.use(r.buffer.subspan(16, 48));
  REQUIRE(before.has_value());
  CHECK(before->data() == r.buffer.data());
  CHECK_EQ(before->size(), 16u);
  CHECK(allocate_framebuffer(fw, small, anywhere).has_value());
  CHECK_EQ(r.hw.last, 0xc0001040u | property_channel);
  REQUIRE(fw.use(*before).has_value());
  CHECK(fw.temperature().has_value());
  CHECK_EQ(r.hw.last, 0xc0001000u | property_channel);

  r.hw.late = true;
  CHECK(!fw.temperature());
  CHECK(fw.use(r.buffer.subspan(16, 48)).error() == firmware_error::of(mailbox_error::abandoned));
  CHECK(fw.buffer().answer().data() == r.buffer.data());
  r.hw.answer_held();
  CHECK(fw.use(r.buffer.subspan(16, 48)).has_value());
}

// --- the framebuffer ------------------------------------------------------------------------

namespace {
constexpr fb_window window{.arm_memory_end = 0x3c000000, .peripherals = 0x3f000000}; // BCM2837
}

TEST_CASE("bcm2835 framebuffer: allocated in one message as asked, and its layout") {
  rig r;
  auto fw = r.fw();
  const auto i = allocate_framebuffer(fw, {.width = 640, .height = 480}, window);
  REQUIRE(i.has_value());
  CHECK_EQ(r.vc.messages, 1u);
  CHECK_EQ(i->width, 640u);
  CHECK_EQ(i->height, 480u);
  CHECK_EQ(i->virtual_width, 640u);
  CHECK_EQ(i->virtual_height, 480u);
  CHECK_EQ(i->depth, 32u);
  CHECK(i->order == pixel_order::rgb);
  CHECK_EQ(i->pitch, 2560u);
  CHECK_EQ(i->size, 2560u * 480);
  CHECK_EQ(i->bus_address, 0xfc100000u);
  CHECK_EQ(i->phys, 0x3c100000u); // the alias bits dropped
  CHECK(r.vc.fb_allocated);
  CHECK_EQ(r.vc.fb.depth, 32u);
  CHECK_EQ(i->offset(1, 2), 2u * 2560 + 4);
  CHECK_EQ(r.hw.s.faults(), 0u);
}

TEST_CASE("bcm2835 framebuffer: pixel values for each depth and order") {
  fb_info i;
  i.depth = 32;
  i.order = pixel_order::rgb;
  CHECK_EQ(i.pixel(0x11, 0x22, 0x33), 0x332211u);
  i.order = pixel_order::bgr;
  CHECK_EQ(i.pixel(0x11, 0x22, 0x33), 0x112233u);
  i.depth = 24;
  CHECK_EQ(i.pixel(0x11, 0x22, 0x33), 0x112233u);
  i.depth = 16;
  i.order = pixel_order::rgb;
  CHECK_EQ(i.pixel(0xff, 0, 0), 0xf800u);
  CHECK_EQ(i.pixel(0, 0xff, 0), 0x07e0u);
  CHECK_EQ(i.pixel(0, 0, 0xff), 0x001fu);
  i.order = pixel_order::bgr;
  CHECK_EQ(i.pixel(0xff, 0, 0), 0x001fu);
  i.depth = 8;
  CHECK_EQ(i.pixel(7, 1, 2), 7u);
  CHECK_EQ(i.offset(3, 1), std::uint64_t{i.pitch} + 3);
}

TEST_CASE("bcm2835 framebuffer: a double-height screen pans; a pan past it is refused") {
  rig r;
  auto fw = r.fw();
  const auto i = allocate_framebuffer(
      fw, {.width = 320, .height = 240, .virtual_height = 480, .depth = 16}, window);
  REQUIRE(i.has_value());
  CHECK_EQ(i->size, 320u * 2 * 480);
  REQUIRE(pan_framebuffer(fw, *i, 0, 240).has_value());
  CHECK_EQ(r.vc.fb.y, 240u);
  const auto messages = r.vc.messages;
  CHECK(pan_framebuffer(fw, *i, 0, 241).error() == refused(firmware_refusal::invalid_argument));
  CHECK(pan_framebuffer(fw, *i, 1, 0).error() == refused(firmware_refusal::invalid_argument));
  CHECK_EQ(r.vc.messages, messages);
  r.vc.fb_offset_clamped = true;
  CHECK(pan_framebuffer(fw, *i, 0, 100).error() == refused(firmware_refusal::not_changed));
}

TEST_CASE("bcm2835 framebuffer: what the firmware did not do as asked is refused and released") {
  struct fault {
    void (*set)(m::firmware_model&);
    fb_error expect;
  };
  const fault faults[] = {
      {[](m::firmware_model& v) { v.fb_max = 512; }, fb_error::not_as_asked},
      {[](m::firmware_model& v) { v.fb_depths = 1u << 2; }, fb_error::not_as_asked},
      {[](m::firmware_model& v) { v.fb_short_pitch = true; }, fb_error::bad_layout},
      {[](m::firmware_model& v) { v.fb_in_arm_memory = true; }, fb_error::overlaps_arm_memory},
      {[](m::firmware_model& v) { v.fb_offset_clamped = true; }, fb_error::not_as_asked},
      {[](m::firmware_model& v) { v.fb_out_of_memory = true; }, fb_error::no_memory},
  };
  for (const auto& f : faults) {
    rig r;
    auto fw = r.fw();
    f.set(r.vc);
    r.vc.fb.x = 3; // an offset left from before: a firmware that ignores the pan keeps it
    const auto i = allocate_framebuffer(fw, {.width = 640, .height = 480}, window);
    REQUIRE(!i.has_value());
    CHECK(i.error().what == f.expect);
    CHECK(!r.vc.fb_allocated); // given back
    CHECK_EQ(r.vc.messages, 2u);
  }
}

TEST_CASE("bcm2835 framebuffer: one allocated by an answer that lacks another tag is released") {
  rig r;
  auto fw = r.fw();
  bool first = true;
  r.hw.firmware = [&](std::uint32_t* w, std::uint32_t n) {
    r.vc(w, n);
    if (!std::exchange(first, false))
      return;
    for (std::uint32_t at = 2; at + 2 < n && w[at] != 0; at += 3 + w[at + 1] / 4)
      if (w[at] == tag::fb_pitch)
        w[at + 2] = 0; // the pitch tag, left unanswered
  };
  const auto i = allocate_framebuffer(fw, {.width = 640, .height = 480}, window);
  REQUIRE(!i.has_value());
  CHECK(i.error() == fb_failure{fb_error::firmware, prop(property_error::tag_unanswered)});
  CHECK_EQ(r.vc.fb_allocations, 1u);
  CHECK_EQ(r.vc.fb_releases, 1u);
  CHECK(!r.vc.fb_allocated);
}

TEST_CASE("bcm2835 framebuffer: the alignment asked for reaches the firmware") {
  rig r;
  auto fw = r.fw();
  std::uint32_t asked = 0;
  r.hw.firmware = [&](std::uint32_t* w, std::uint32_t n) {
    for (std::uint32_t at = 2; at + 3 < n && w[at] != 0; at += 3 + w[at + 1] / 4)
      if (w[at] == tag::fb_allocate)
        asked = w[at + 3];
    r.vc(w, n);
  };
  REQUIRE(allocate_framebuffer(fw, {.width = 64, .height = 64, .alignment = 65'536}, window)
              .has_value());
  CHECK_EQ(asked, 65'536u);
  // The model's buffer is 1 MiB into the VideoCore's memory: aligned to that and no further.
  CHECK(allocate_framebuffer(fw, {.width = 64, .height = 64, .alignment = 1u << 20}, window)
            .has_value());
  const auto coarse =
      allocate_framebuffer(fw, {.width = 64, .height = 64, .alignment = 1u << 21}, window);
  REQUIRE(!coarse.has_value());
  CHECK(coarse.error().what == fb_error::bad_layout);
  CHECK(!r.vc.fb_allocated);
}

TEST_CASE("bcm2835 framebuffer: requests refused before anything is sent") {
  rig r;
  auto fw = r.fw();
  const fb_request bad[] = {
      {.width = 0, .height = 480},
      {.width = 640, .height = 0},
      {.width = fb_max_dimension + 1, .height = 480},
      {.width = 640, .height = 480, .virtual_width = 320},
      {.width = 640, .height = 480, .virtual_height = fb_max_dimension + 1},
      {.width = 640, .height = 480, .depth = 12},
      {.width = 640, .height = 480, .depth = 0},
      {.width = 640, .height = 480, .alignment = 0},
      {.width = 640, .height = 480, .alignment = 48},
      {.width = 640, .height = 480, .order = static_cast<pixel_order>(2)},
  };
  for (const auto& q : bad)
    CHECK(allocate_framebuffer(fw, q, window).error().what == fb_error::invalid_argument);
  CHECK_EQ(r.vc.messages, 0u);
  CHECK_EQ(r.hw.calls, 0u);
}

TEST_CASE("bcm2835 framebuffer: a firmware or mailbox failure is reported as such") {
  rig r;
  auto fw = r.fw();
  r.vc.unknown_tags = true;
  const auto i = allocate_framebuffer(fw, {.width = 64, .height = 64}, window);
  CHECK(i.error() == fb_failure{fb_error::firmware, prop(property_error::tag_unanswered)});
  CHECK_EQ(r.vc.messages, 1u); // nothing to give back, so no release
  r.vc.unknown_tags = false;
  r.hw.answer = false;
  CHECK(allocate_framebuffer(fw, {.width = 64, .height = 64}, window).error() ==
        (fb_failure{fb_error::firmware, firmware_error::of(mailbox_error::no_answer)}));
  // The buffer is the VideoCore's until it answers: refused without sending.
  CHECK(allocate_framebuffer(fw, {.width = 64, .height = 64}, window).error() ==
        (fb_failure{fb_error::firmware, firmware_error::of(mailbox_error::abandoned)}));
  // A property buffer too small for the message.
  rig small;
  firmware<m::bus, m::test_memory> tiny{small.hw.s.bus(), small.buffer.first(16), 0xc0000000};
  CHECK(allocate_framebuffer(tiny, {.width = 64, .height = 64}, window).error() ==
        (fb_failure{fb_error::firmware, prop(property_error::no_room)}));
}

TEST_CASE("bcm2835 framebuffer: blank, release and the palette") {
  rig r;
  auto fw = r.fw();
  REQUIRE(blank_framebuffer(fw, true).has_value());
  CHECK(r.vc.blanked);
  REQUIRE(blank_framebuffer(fw, false).has_value());
  CHECK(!r.vc.blanked);
  REQUIRE(allocate_framebuffer(fw, {.width = 64, .height = 64, .depth = 8}, window).has_value());
  const std::uint32_t colors[] = {0x0000ff, 0x00ff00, 0xff0000};
  REQUIRE(set_palette(fw, 253, colors).has_value());
  CHECK_EQ(r.vc.palette[253], 0x0000ffu);
  CHECK_EQ(r.vc.palette[255], 0xff0000u);
  std::array<std::uint32_t, 256> full{};
  full[255] = 7;
  REQUIRE(set_palette(fw, 0, full).has_value());
  CHECK_EQ(r.vc.palette[255], 7u);
  const auto messages = r.vc.messages;
  CHECK(set_palette(fw, 254, colors).error() == refused(firmware_refusal::invalid_argument));
  CHECK(set_palette(fw, 256, std::span<const std::uint32_t>(colors, 1)).error() ==
        refused(firmware_refusal::invalid_argument));
  CHECK(set_palette(fw, 0, std::span<const std::uint32_t>{}).error() ==
        refused(firmware_refusal::invalid_argument));
  CHECK_EQ(r.vc.messages, messages);
  r.vc.refuse_palette = true;
  CHECK(set_palette(fw, 0, colors).error() == refused(firmware_refusal::not_changed));
  REQUIRE(release_framebuffer(fw).has_value());
  CHECK(!r.vc.fb_allocated);
}

TEST_CASE("bcm2835 framebuffer: the answer's checks, on words written by hand") {
  // A well-formed answer, then one check broken at a time.
  const fb_request q{.width = 4, .height = 2};
  const auto answer = [](std::uint32_t pitch, std::uint32_t base, std::uint32_t size) {
    return std::array<std::uint32_t, 40>{40 * 4,
                                         0x80000000u, //
                                         tag::fb_set_physical_size,
                                         8,
                                         0x80000008u,
                                         4,
                                         2, //
                                         tag::fb_set_virtual_size,
                                         8,
                                         0x80000008u,
                                         4,
                                         2, //
                                         tag::fb_set_depth,
                                         4,
                                         0x80000004u,
                                         32, //
                                         tag::fb_set_pixel_order,
                                         4,
                                         0x80000004u,
                                         1, //
                                         tag::fb_set_virtual_offset,
                                         8,
                                         0x80000008u,
                                         0,
                                         0, //
                                         tag::fb_allocate,
                                         8,
                                         0x80000008u,
                                         base,
                                         size, //
                                         tag::fb_pitch,
                                         4,
                                         0x80000004u,
                                         pitch, //
                                         0};
  };
  auto ok = answer(16, 0xc0000000u | 0x3e000000u, 32);
  const auto i = parse_framebuffer(ok, q, window);
  REQUIRE(i.has_value());
  CHECK_EQ(i->phys, 0x3e000000u);
  CHECK(parse_framebuffer(answer(15, 0x3e000000u, 32), q, window).error().what ==
        fb_error::bad_layout); // a line does not fit the pitch
  CHECK(parse_framebuffer(answer(16, 0x3e000000u, 31), q, window).error().what ==
        fb_error::bad_layout); // the lines do not fit the size
  CHECK(parse_framebuffer(answer(16, 0x3efff000u, 0x1000), q, window).has_value());
  CHECK(parse_framebuffer(answer(16, 0x3efff000u, 0x1001), q, window).error().what ==
        fb_error::overlaps_registers); // its last byte
  CHECK(parse_framebuffer(answer(16, 0x3f000000u, 32), q, window).error().what ==
        fb_error::overlaps_registers);
  // A board whose registers lie elsewhere (a BCM2711): the VideoCore's 1 GiB is the limit.
  const fb_window elsewhere{.arm_memory_end = 0x3c000000, .peripherals = 0xfe000000};
  CHECK(parse_framebuffer(answer(16, 0x3ffff000u, 0x1000), q, elsewhere).has_value());
  CHECK(parse_framebuffer(answer(16, 0x3ffff000u, 0x1001), q, elsewhere).error().what ==
        fb_error::bad_layout);
  CHECK(parse_framebuffer(answer(16, 0x3e000800u, 32), q, window).error().what ==
        fb_error::bad_layout); // not at a multiple of 4096, the request's alignment
  CHECK(parse_framebuffer(answer(16, 0x3bfff000u, 0x2000), q, window).error().what ==
        fb_error::overlaps_arm_memory);
  CHECK(parse_framebuffer(answer(16, 0, 32), q, window).error().what == fb_error::no_memory);
  auto unanswered = ok;
  unanswered[32] = 0x00000000u; // the pitch tag's code: not answered
  CHECK(parse_framebuffer(unanswered, q, window).error() ==
        (fb_failure{fb_error::firmware, prop(property_error::tag_unanswered)}));
  auto order = ok;
  order[19] = 0; // BGR answered for RGB
  CHECK(parse_framebuffer(order, q, window).error().what == fb_error::not_as_asked);
}

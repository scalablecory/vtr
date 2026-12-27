// A model of the VideoCore firmware's property channel for the tags firmware.hpp and
// framebuffer.hpp send (board, OTP, clocks, power domains, temperature and throttling, the
// framebuffer), written from the firmware's documented "Mailbox property interface". Not for
// images. It answers the way the firmware
// does: a tag it handles gets bit 31 and its response length in its code word, a tag it does
// not know is left untouched (the caller sees tag_unanswered), a framebuffer setting in a
// message takes effect for the rest of that message (an allocation in it is for the new
// settings). Hooked into mailbox_model (models.hpp) through `firmware`.
//
// Faults (each a way a firmware or a board can answer):
//   unknown_tags          every tag is left unanswered
//   wrong_id              answers naming another clock or device than asked
//   stuck_power           power domains stay off whatever is asked
//   short_answer          every answer's length is 4 bytes short
//   fb_max                the largest width/height it accepts (it clamps a larger one)
//   fb_depths             the depths it accepts (bit d/8); another is answered as 16
//   fb_out_of_memory      allocation answers address 0
//   fb_own_order          the pixel order that it keeps to, whatever is asked
//   fb_line_padding       bytes that each line has behind its pixels: no fault, but allowed
//   fb_short_pitch        the pitch answered is one byte short of a line
//   fb_in_arm_memory      the buffer is placed in the ARM's memory
//   fb_offset_clamped     the panning offset answered is 0, 0 whatever is asked
//   refuse_palette        a palette request is answered invalid (1)
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vtr/bcm2835/firmware.hpp>

namespace vtr::bcm2835::testing {

// The firmware of one board: its state is what the board is, its faults how it answers. Call
// it with a message's words, as mailbox_model's `firmware` does.
struct firmware_model {
  // --- state ------------------------------------------------------------------------------
  std::uint32_t revision = 0xa02082; // Pi 3B, 1 GB, Sony UK, BCM2837
  std::uint64_t serial = 0x00000000c0ffee42ull;
  std::array<std::uint8_t, 6> network_address{0xb8, 0x27, 0xeb, 0xff, 0xee, 0x42};
  // A power domain.
  struct power {
    bool on = false;
    std::uint32_t timing_us = 1500;
  };
  std::array<power, 9> domains{};
  // A clock the firmware owns, rates in hertz.
  struct clock {
    bool exists = false, on = false;
    std::uint32_t rate = 0, min = 0, max = 0;
  };
  std::array<clock, 15> clocks{};
  std::uint32_t temperature_mc = 47'234, max_temperature_mc = 85'000;
  std::uint32_t throttle_now = 0, throttle_sticky = 0; // sticky: bits 16 to 19
  std::array<std::uint32_t, 8> otp{};
  // The framebuffer: its settings, where the VideoCore keeps it, whether it is allocated.
  struct fb_state {
    std::uint32_t width = 640, height = 480, vw = 640, vh = 480; // vw, vh: the virtual size
    std::uint32_t depth = 16, order = 1, x = 0, y = 0;
  } fb;
  std::uint32_t vc_base = 0x3c000000u, vc_size = 0x04000000u, bus_alias = 0xc0000000u;
  bool fb_allocated = false;
  unsigned fb_allocations = 0, fb_releases = 0;
  bool blanked = false;
  std::array<std::uint32_t, 256> palette{};
  unsigned messages = 0;

  // --- faults -----------------------------------------------------------------------------
  bool unknown_tags = false, wrong_id = false, stuck_power = false, short_answer = false;
  std::uint32_t fb_max = 4096;
  std::uint32_t fb_depths = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4); // 8, 16, 24, 32
  std::optional<std::uint32_t> fb_own_order{};
  std::uint32_t fb_line_padding = 0;
  bool fb_out_of_memory = false, fb_short_pitch = false, fb_in_arm_memory = false,
       fb_offset_clamped = false, refuse_palette = false;

  firmware_model() {
    set_clock(clock_id::emmc, 200'000'000, 50'000'000, 250'000'000);
    set_clock(clock_id::uart, 48'000'000, 1'000'000, 48'000'000);
    set_clock(clock_id::arm, 600'000'000, 600'000'000, 1'200'000'000);
    set_clock(clock_id::core, 250'000'000, 250'000'000, 400'000'000);
    set_clock(clock_id::pwm, 100'000'000, 1'000'000, 125'000'000);
  }
  void set_clock(std::uint32_t id, std::uint32_t rate, std::uint32_t min, std::uint32_t max) {
    clocks[id] = {true, true, rate, min, max};
  }
  [[nodiscard]] std::uint32_t pitch() const { return pitch_of(fb); }
  [[nodiscard]] std::uint32_t pitch_of(const fb_state& of) const {
    return of.vw * (of.depth / 8) + fb_line_padding;
  }
  [[nodiscard]] std::uint32_t fb_bus() const {
    const std::uint32_t phys = fb_in_arm_memory ? 0x00100000u : vc_base + 0x00100000u;
    return phys | bus_alias;
  }

  // --- the firmware's side ----------------------------------------------------------------
  void operator()(std::uint32_t* w, std::uint32_t n) {
    ++messages;
    fb_state pending = fb;
    std::uint32_t at = 2;
    while (at + 3 <= n && w[at] != 0) {
      const std::uint32_t id = w[at], room = w[at + 1] / 4;
      std::uint32_t* v = w + at + 3;
      const std::uint32_t len = unknown_tags ? unknown : answer(id, v, room, pending);
      if (len != unknown) {
        const std::uint32_t l = short_answer && len >= 4 ? len - 4 : len;
        w[at + 2] = 0x80000000u | l;
      }
      at += 3 + room;
    }
    fb = pending;
    w[1] = 0x80000000u;
  }

private:
  static constexpr std::uint32_t unknown = 0xffffffffu;
  std::uint32_t echo(std::uint32_t id) const { return wrong_id ? id + 1 : id; }
  // A tag's answer into v (room words); its length in bytes, `unknown` when unknown.
  std::uint32_t answer(std::uint32_t id, std::uint32_t* v, std::uint32_t room, fb_state& p) {
    switch (id) {
    case tag::board_revision:
      v[0] = revision;
      return 4;
    case tag::board_model:
      v[0] = 0;
      return 4;
    case tag::board_serial:
      v[0] = static_cast<std::uint32_t>(serial);
      v[1] = static_cast<std::uint32_t>(serial >> 32);
      return 8;
    case tag::arm_memory: // up to the VideoCore's own
      v[0] = 0;
      v[1] = vc_base;
      return 8;
    case tag::mac_address: // in network order, the rest of the two words 0
      v[0] = v[1] = 0;
      for (unsigned i = 0; i < network_address.size(); ++i)
        v[i / 4] |= std::uint32_t{network_address[i]} << (8 * (i % 4));
      return 6;
    case tag::customer_otp: {
      const std::uint32_t first = v[0], count = v[1];
      for (std::uint32_t i = 0; i < count && first + i < otp.size() && 2 + i < room; ++i)
        v[2 + i] = otp[first + i];
      v[0] = echo(first);
      return 8 + 4 * count;
    }
    case tag::power_state:
    case tag::set_power_state:
    case tag::power_timing:
      return power_tag(id, v);
    case tag::clock_state:
    case tag::set_clock_state:
    case tag::clock_rate:
    case tag::set_clock_rate:
    case tag::max_clock_rate:
    case tag::min_clock_rate:
    case tag::measured_clock_rate:
      return clock_tag(id, v);
    case tag::temperature:
      v[0] = echo(v[0]);
      v[1] = temperature_mc;
      return 8;
    case tag::max_temperature:
      v[0] = echo(v[0]);
      v[1] = max_temperature_mc;
      return 8;
    case tag::throttled: {
      const std::uint32_t clear = v[0];
      v[0] = throttle_now | throttle_sticky;
      throttle_sticky &= ~((clear & 0xfu) << 16);
      return 4;
    }
    default:
      return fb_tag(id, v, room, p);
    }
  }
  std::uint32_t power_tag(std::uint32_t id, std::uint32_t* v) {
    const std::uint32_t dev = v[0];
    v[0] = echo(dev);
    if (dev >= domains.size()) {
      v[1] = 2; // no such device
      return 8;
    }
    if (id == tag::set_power_state && !stuck_power)
      domains[dev].on = (v[1] & 1u) != 0;
    v[1] = id == tag::power_timing ? domains[dev].timing_us : (domains[dev].on ? 1u : 0u);
    return 8;
  }
  std::uint32_t clock_tag(std::uint32_t id, std::uint32_t* v) {
    const std::uint32_t c = v[0];
    v[0] = echo(c);
    const bool known = c < clocks.size() && clocks[c].exists;
    if (!known) {
      v[1] = id == tag::clock_state || id == tag::set_clock_state ? 2u : 0u;
      return 8;
    }
    clock& k = clocks[c];
    switch (id) {
    case tag::clock_state:
      v[1] = k.on ? 1u : 0u;
      break;
    case tag::set_clock_state:
      k.on = (v[1] & 1u) != 0;
      v[1] = k.on ? 1u : 0u;
      break;
    case tag::set_clock_rate:
      k.rate = v[1] < k.min ? k.min : v[1] > k.max ? k.max : v[1];
      v[1] = k.rate;
      break;
    case tag::max_clock_rate:
      v[1] = k.max;
      break;
    case tag::min_clock_rate:
      v[1] = k.min;
      break;
    default: // the rate, measured or set
      v[1] = k.on ? k.rate : 0;
      break;
    }
    return 8;
  }
  std::uint32_t fb_tag(std::uint32_t id, std::uint32_t* v, std::uint32_t room, fb_state& p) {
    const auto clamp = [&](std::uint32_t x) { return x > fb_max ? fb_max : x; };
    switch (id) {
    case tag::fb_set_physical_size:
      p.width = clamp(v[0]);
      p.height = clamp(v[1]);
      v[0] = p.width;
      v[1] = p.height;
      return 8;
    case tag::fb_set_virtual_size:
      p.vw = clamp(v[0]);
      p.vh = clamp(v[1]);
      v[0] = p.vw;
      v[1] = p.vh;
      return 8;
    case tag::fb_set_depth:
      p.depth = (v[0] % 8 == 0 && v[0] / 8 < 32 && ((fb_depths >> (v[0] / 8)) & 1u)) ? v[0] : 16;
      v[0] = p.depth;
      return 4;
    case tag::fb_set_pixel_order:
      p.order = fb_own_order ? *fb_own_order : v[0] & 1u;
      v[0] = p.order;
      return 4;
    case tag::fb_set_virtual_offset:
      if (!fb_offset_clamped) {
        p.x = v[0] > p.vw - p.width ? p.vw - p.width : v[0];
        p.y = v[1] > p.vh - p.height ? p.vh - p.height : v[1];
      }
      v[0] = p.x;
      v[1] = p.y;
      return 8;
    case tag::fb_allocate: {
      const std::uint32_t size = pitch_of(p) * p.vh;
      if (fb_out_of_memory || size > vc_size - 0x00100000u) {
        v[0] = 0;
        v[1] = 0;
        return 8;
      }
      fb_allocated = true;
      ++fb_allocations;
      v[0] = fb_bus();
      v[1] = size;
      return 8;
    }
    case tag::fb_release:
      fb_allocated = false;
      ++fb_releases;
      return 0; // answered, with no value
    case tag::fb_pitch:
      v[0] = pitch_of(p) - (fb_short_pitch ? 1 : 0);
      return 4;
    case tag::fb_blank:
      blanked = (v[0] & 1u) != 0;
      v[0] = blanked ? 1u : 0u;
      return 4;
    case tag::fb_set_palette: {
      const std::uint32_t first = v[0], count = v[1];
      if (refuse_palette || first > 255 || count < 1 || count > 256 - first || 2 + count > room) {
        v[0] = 1;
        return 4;
      }
      for (std::uint32_t i = 0; i < count; ++i)
        palette[first + i] = v[2 + i];
      v[0] = 0;
      return 4;
    }
    default:
      return unknown; // a tag this firmware does not know: unanswered
    }
  }
};

} // namespace vtr::bcm2835::testing

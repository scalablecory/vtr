// The VideoCore mailbox (`brcm,bcm2835-mbox`, 0x7e00b880) and the firmware's property
// channel on it (channel 8, ARM to VideoCore): board revision, memory split, clock rates,
// power domains, the MAC address, the framebuffer.
//
// Mailbox 0 carries the VideoCore's messages to the ARM (read at 0x00, its status at
// 0x18), mailbox 1 the ARM's to the VideoCore (written at 0x20, its status at 0x38). A
// message is a 32-bit word: a 16-byte-aligned buffer's bus address in bits 31:4, the
// channel in bits 3:0.
//
// A property request is a buffer of little-endian 32-bit words: its size in bytes, a code
// (0 for a request; 0x80000000 in a response that was processed, 0x80000001 for a parse
// error), tags, and an end tag 0. A tag is its id, its value buffer's size in bytes, a
// request/response code (bit 31 set in a response, bits 30:0 the response's value length)
// and the value buffer, padded to 4 bytes. The firmware writes the responses in place.
//
// The response is untrusted input (a firmware bug, or a device that is not what the
// device tree says): `property_buffer::find` checks every size against the buffer and the
// response bit before it gives out a value.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

namespace mailbox_regs {
struct read0 : regs::reg<0x00, std::uint32_t, regs::access::ro> {};
struct status0 : regs::reg<0x18, std::uint32_t, regs::access::ro> {};
struct config0 : regs::reg<0x1c, std::uint32_t, regs::access::rw> {};
struct write1 : regs::reg<0x20, std::uint32_t, regs::access::wo> {};
struct status1 : regs::reg<0x38, std::uint32_t, regs::access::ro> {};
inline constexpr std::uint32_t full = 1u << 31, empty = 1u << 30;
inline constexpr std::uint32_t interrupt_on_message = 1u << 0; // config0
} // namespace mailbox_regs

inline constexpr unsigned property_channel = 8;
// How long a call waits in all (for an earlier call's late answer, for room to send, for
// its own answer): as long as Linux's drivers/firmware/raspberrypi.c waits for an answer.
inline constexpr time::duration mailbox_wait = time::seconds(1);

// The time of a program that has no clock yet: each reading is one look at a mailbox
// status later, taken as 100 ns (a register read on a Cortex-A53).
class poll_clock {
public:
  static constexpr time::duration step = time::nanoseconds(100);
  time::instant now() noexcept { return now_ += step; }

private:
  time::instant now_{};
};

enum class mailbox_error : std::uint8_t {
  misaligned, // the buffer's bus address is not 16-byte aligned or does not fit 32 bits, or
              // the buffer shares a cache line with other data (firmware.hpp)
  busy,       // no time was left to send: mailbox 1 stayed full, mailbox 0 was never empty,
              // or an earlier call's late answer took it. Nothing was sent
  no_answer,  // mailbox 0 stayed empty, or held only messages that are not the answer
  abandoned,  // an earlier call is still unanswered: its buffer is still the VideoCore's
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(mailbox_error why) noexcept {
  switch (why) {
  case mailbox_error::misaligned:
    return "the memory for a question to the firmware is not where it may be";
  case mailbox_error::busy:
    return "the firmware takes no question now: it is busy with earlier ones";
  case mailbox_error::no_answer:
    return "the firmware does not answer";
  case mailbox_error::abandoned:
    return "the firmware still owes the answer to an earlier question";
  }
  return "unknown error";
}

// Its calls block: the core does nothing else until the answer or `mailbox_wait`. They are
// for start-up, before an executor has work that must go on. `Clock` bounds the wait; it
// must advance by itself, so give the platform's, or leave the default, which counts looks.
template <regs::bus B, time::clock Clock = poll_clock>
class mailbox {
public:
  explicit mailbox(B bus, Clock clock = {}) noexcept : r_(bus), clock_(clock) {}

  // Sends `bus_address` (the buffer as the VideoCore sees it) on `channel` and waits for
  // its answer, the same word. Every other message is dropped and counted: this object owns
  // the mailbox, so it is the answer to a call of an earlier stage (a boot loader's). What
  // is there before the call is dropped first, since it may name the same buffer. The caller
  // has cleaned the buffer to the point of coherency and invalidates it after.
  //
  // A call that ended without its answer (no_answer) leaves the message, and its buffer,
  // with the VideoCore: a late answer would be taken for the next call's if that names the
  // same buffer, and the late response would land on the new request. So the next call
  // first waits for that answer (reclaim) and is refused with `abandoned`, sending nothing,
  // while it has not come (P13B-9). A second mailbox object with a buffer of its own can
  // ask meanwhile: it drops the late answer, so the first object stays abandoned.
  std::expected<void, mailbox_error> call(unsigned channel, std::uint64_t bus_address) noexcept {
    if ((bus_address & 0xf) || bus_address > 0xffffffffu || channel > 0xf)
      return std::unexpected(mailbox_error::misaligned);
    if (!reclaim())
      return std::unexpected(mailbox_error::abandoned);
    const time::instant end = clock_.now() + (mailbox_wait - reclaimed_);
    reclaimed_ = {};
    const auto message = static_cast<std::uint32_t>(bus_address) | channel;
    while (!empty() && clock_.now() < end)
      drop();
    do {
      if (clock_.now() >= end)
        return std::unexpected(mailbox_error::busy);
    } while (r_.template read<mailbox_regs::status1>().raw() & mailbox_regs::full);
    r_.template write<mailbox_regs::write1>(message);
    outstanding_ = message;
    pending_ = true;
    if (!await_answer(end))
      return std::unexpected(mailbox_error::no_answer);
    return {};
  }
  // True when no call is waiting for its answer: none ended without one, or its late
  // answer has come now (waited for at most mailbox_wait; other messages read meanwhile are
  // dropped and counted). What it waited is taken off the next call's bound, so that the
  // two together wait no longer than one. A lost answer is waited for once: later calls take
  // what is in the mailbox and are refused at once if the answer is not there.
  bool reclaim() noexcept {
    if (!pending_)
      return true;
    const time::instant start = clock_.now();
    if (!await_answer(start + mailbox_wait, given_up_)) {
      given_up_ = true;
      return false;
    }
    reclaimed_ = clock_.now() - start;
    return true;
  }

  // --- without holding the core, for one who waits for the answer himself (question.hpp) ---
  // Whether the mailbox interrupts while a message to the ARM is in it. The BCM2835 manual does
  // not describe the mailbox: this is the bit that Linux's bcm2835-mailbox.c sets
  // (ARM_MC_IHAVEDATAIRQEN).
  void interrupt(bool on) noexcept {
    r_.template write<mailbox_regs::config0>(on ? mailbox_regs::interrupt_on_message : 0u);
  }
  // Sends `message`, a buffer's bus address with the channel in its low four bits. False when the
  // VideoCore has not read the earlier ones: nothing was sent.
  [[nodiscard]] bool post(std::uint32_t message) noexcept {
    if (r_.template read<mailbox_regs::status1>().raw() & mailbox_regs::full)
      return false;
    r_.template write<mailbox_regs::write1>(message);
    return true;
  }
  // The oldest message in the mailbox, if there is one. The late answer to a call of this object
  // is not among them: it gives that call's buffer back (reclaim). The other way round, a call
  // drops what was posted (foreign() counts it), though the VideoCore has answered it in place.
  [[nodiscard]] std::optional<std::uint32_t> take() noexcept {
    while (!empty()) {
      const std::uint32_t message = r_.template read<mailbox_regs::read0>().raw();
      if (!pending_ || message != outstanding_)
        return message;
      pending_ = given_up_ = false;
    }
    return std::nullopt;
  }

  // A call's buffer is still the VideoCore's (reclaim has not seen its answer).
  [[nodiscard]] bool abandoned() const noexcept { return pending_; }
  // Messages dropped because they answered no call of this object.
  [[nodiscard]] std::uint64_t foreign() const noexcept { return foreign_; }

private:
  bool empty() noexcept {
    return (r_.template read<mailbox_regs::status0>().raw() & mailbox_regs::empty) != 0;
  }
  void drop() noexcept {
    (void)r_.template read<mailbox_regs::read0>();
    ++foreign_;
  }
  // Waits until `end` for the answer to outstanding_, dropping other messages; with
  // `only_look`, no longer than until the mailbox is empty. The time is read before each
  // look, so an answer that is there when the time is up is still taken (an interrupt
  // handler may have used up the time).
  bool await_answer(time::instant end, bool only_look = false) noexcept {
    for (bool last = false; !last;) {
      last = clock_.now() >= end;
      if (empty()) {
        last = last || only_look;
        continue;
      }
      if (r_.template read<mailbox_regs::read0>().raw() == outstanding_) {
        pending_ = given_up_ = false;
        return true;
      }
      ++foreign_;
    }
    return false;
  }

  regs::block<B> r_;
  [[no_unique_address]] Clock clock_;
  std::uint64_t foreign_ = 0;
  time::duration reclaimed_{};    // what reclaim() waited, until the next call counts it
  std::uint32_t outstanding_ = 0; // the last message sent; its answer is due while pending_
  bool pending_ = false;
  bool given_up_ = false; // only while pending_: reclaim() has waited mailbox_wait for it
};

// Property tags this code uses (the firmware's "Mailbox property interface").
namespace tag {
inline constexpr std::uint32_t firmware_revision = 0x00000001;
inline constexpr std::uint32_t board_model = 0x00010001, board_revision = 0x00010002,
                               mac_address = 0x00010003, board_serial = 0x00010004,
                               arm_memory = 0x00010005, vc_memory = 0x00010006;
inline constexpr std::uint32_t power_state = 0x00020001, power_timing = 0x00020002,
                               set_power_state = 0x00028001;
inline constexpr std::uint32_t clock_state = 0x00030001, set_clock_state = 0x00038001;
inline constexpr std::uint32_t clock_rate = 0x00030002, set_clock_rate = 0x00038002,
                               max_clock_rate = 0x00030004, min_clock_rate = 0x00030007,
                               measured_clock_rate = 0x00030047;
inline constexpr std::uint32_t temperature = 0x00030006, max_temperature = 0x0003000a;
inline constexpr std::uint32_t throttled = 0x00030046;
inline constexpr std::uint32_t customer_otp = 0x00030021;
// The framebuffer (framebuffer.hpp): get 0x0004xxxx, test 0x0004 4xxx, set 0x0004 8xxx.
inline constexpr std::uint32_t fb_allocate = 0x00040001, fb_release = 0x00048001,
                               fb_blank = 0x00040002, fb_physical_size = 0x00040003,
                               fb_set_physical_size = 0x00048003, fb_virtual_size = 0x00040004,
                               fb_set_virtual_size = 0x00048004, fb_depth = 0x00040005,
                               fb_set_depth = 0x00048005, fb_pixel_order = 0x00040006,
                               fb_set_pixel_order = 0x00048006, fb_alpha_mode = 0x00040007,
                               fb_set_alpha_mode = 0x00048007, fb_pitch = 0x00040008,
                               fb_virtual_offset = 0x00040009, fb_set_virtual_offset = 0x00048009,
                               fb_overscan = 0x0004000a, fb_set_overscan = 0x0004800a,
                               fb_palette = 0x0004000b, fb_set_palette = 0x0004800b;
} // namespace tag
// Clock ids (get and set clock rate, clock state).
namespace clock_id {
inline constexpr std::uint32_t emmc = 1, uart = 2, arm = 3, core = 4, v3d = 5, h264 = 6, isp = 7,
                               sdram = 8, pixel = 9, pwm = 10, hevc = 11, emmc2 = 12, m2mc = 13,
                               pixel_bvb = 14;
}
// Power device ids (get and set power state).
namespace power_device {
inline constexpr std::uint32_t sd_card = 0, uart0 = 1, uart1 = 2, usb_hcd = 3, i2c0 = 4, i2c1 = 5,
                               i2c2 = 6, spi = 7, ccp2tx = 8;
}

enum class property_error : std::uint8_t {
  no_room,        // the request does not fit the buffer
  not_answered,   // the buffer's code is not 0x80000000 (unprocessed, or a parse error)
  bad_layout,     // a size in the response runs past the buffer, or no end tag
  no_tag,         // the tag is not in the response
  tag_unanswered, // the tag's response bit is clear (the firmware does not know it)
  short_value,    // the response's value is shorter than asked
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(property_error why) noexcept {
  switch (why) {
  case property_error::no_room:
    return "the question to the firmware does not fit its memory";
  case property_error::not_answered:
    return "the firmware did not understand the question";
  case property_error::bad_layout:
    return "the firmware's answer is damaged";
  case property_error::no_tag:
    return "the firmware's answer is to another question";
  case property_error::tag_unanswered:
    return "the firmware does not know the question: is it older than the board?";
  case property_error::short_value:
    return "the firmware's answer is shorter than it should be";
  }
  return "unknown error";
}

// A property request built in, and its response read from, caller-owned memory (16-byte
// aligned, in memory the VideoCore reaches). Nothing is allocated.
class property_buffer {
public:
  static constexpr std::uint32_t request = 0, answered = 0x80000000u;

  explicit property_buffer(std::span<std::uint32_t> words) noexcept : w_(words) { clear(); }

  // Starts a new request (size and code; no tags).
  void clear() noexcept {
    used_ = 2;
    if (w_.size() >= 3) {
      w_[0] = 12;
      w_[1] = request;
      w_[2] = 0;
    }
  }
  // Appends tag `id` with `value` as its request and room for `response_words` words of
  // response (the value buffer is the larger of the two). False if it does not fit.
  bool add(std::uint32_t id, std::span<const std::uint32_t> value,
           std::size_t response_words) noexcept {
    const std::size_t room = value.size() > response_words ? value.size() : response_words;
    if (w_.size() < 3 || room > (w_.size() - used_) || w_.size() - used_ - room < 4)
      return false; // tag header 3 words, the value, the end tag
    w_[used_] = id;
    w_[used_ + 1] = static_cast<std::uint32_t>(room * 4);
    w_[used_ + 2] = static_cast<std::uint32_t>(value.size() * 4);
    for (std::size_t i = 0; i < room; ++i)
      w_[used_ + 3 + i] = i < value.size() ? value[i] : 0;
    used_ += 3 + room;
    w_[used_] = 0; // end tag
    w_[0] = static_cast<std::uint32_t>((used_ + 1) * 4);
    return true;
  }
  // A tag whose request value is `head` then `tail` (a palette: its first entry and count,
  // then the colours), without copying them into one array first.
  bool add_split(std::uint32_t id, std::span<const std::uint32_t> head,
                 std::span<const std::uint32_t> tail, std::size_t response_words) noexcept {
    const std::size_t n = head.size() + tail.size();
    const std::size_t room = n > response_words ? n : response_words;
    if (w_.size() < 3 || room > (w_.size() - used_) || w_.size() - used_ - room < 4)
      return false;
    w_[used_] = id;
    w_[used_ + 1] = static_cast<std::uint32_t>(room * 4);
    w_[used_ + 2] = static_cast<std::uint32_t>(n * 4);
    for (std::size_t i = 0; i < room; ++i)
      w_[used_ + 3 + i] = i < head.size() ? head[i] : i < n ? tail[i - head.size()] : 0;
    used_ += 3 + room;
    w_[used_] = 0;
    w_[0] = static_cast<std::uint32_t>((used_ + 1) * 4);
    return true;
  }
  [[nodiscard]] std::span<const std::uint32_t> words() const noexcept {
    return w_.first(used_ + 1 <= w_.size() ? used_ + 1 : w_.size());
  }
  [[nodiscard]] std::span<std::uint32_t> storage() noexcept { return w_; }
  // The whole buffer, as the firmware left it (to parse several tags' answers).
  [[nodiscard]] std::span<const std::uint32_t> answer() const noexcept { return w_; }

  // The response value of tag `id`: at least `min_words` words, as the firmware wrote
  // them, a partial last word counted (its length may be shorter than the value buffer;
  // a longer one is cut to it).
  [[nodiscard]] std::expected<std::span<const std::uint32_t>, property_error>
  find(std::uint32_t id, std::size_t min_words) const noexcept {
    return find_in(w_, id, min_words);
  }

  // The same over any words (the fuzz target's entry): only `words` is read.
  static std::expected<std::span<const std::uint32_t>, property_error>
  find_in(std::span<const std::uint32_t> words, std::uint32_t id, std::size_t min_words) noexcept {
    if (words.size() < 3)
      return std::unexpected(property_error::bad_layout);
    if (words[1] != answered)
      return std::unexpected(property_error::not_answered);
    const std::uint32_t size = words[0];
    if (size % 4 || size / 4 > words.size() || size < 12)
      return std::unexpected(property_error::bad_layout);
    const std::span<const std::uint32_t> all = words.first(size / 4);
    std::size_t at = 2;
    while (at < all.size()) {
      const std::uint32_t t = all[at];
      if (t == 0)
        return std::unexpected(property_error::no_tag);
      if (all.size() - at < 3)
        return std::unexpected(property_error::bad_layout);
      const std::uint32_t bytes = all[at + 1], code = all[at + 2];
      if (bytes % 4 || bytes / 4 > all.size() - at - 3)
        return std::unexpected(property_error::bad_layout);
      if (t == id) {
        if (!(code & 0x80000000u))
          return std::unexpected(property_error::tag_unanswered);
        // The words what was written touches: the firmware answers the MAC address in six
        // bytes (the rest of its second word is the request's, zeroed by add()).
        std::size_t len = ((code & 0x7fffffffu) + 3) / 4;
        if (len > bytes / 4)
          len = bytes / 4;
        if (len < min_words)
          return std::unexpected(property_error::short_value);
        return all.subspan(at + 3, len);
      }
      at += 3 + bytes / 4;
    }
    return std::unexpected(property_error::bad_layout); // no end tag inside the size
  }

private:
  std::span<std::uint32_t> w_;
  std::size_t used_ = 2;
};

} // namespace vtr::bcm2835

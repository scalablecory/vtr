// The firmware's property channel as calls: a request built in a buffer the caller owns
// (in memory the VideoCore reaches, 16-byte aligned), sent through the mailbox, answered in
// place. One tag a call (query), or several in one message (begin, add tags, send: the
// framebuffer's settings must arrive together).
//
// One `firmware` object owns the mailbox. After a call without an answer (no_answer) the
// buffer is still the VideoCore's, which may write it at any later time, and only this object
// knows it: a second object would send over it, and take the late answer for its own. So
// make one, over a buffer that lives as long as the program.
//
// Every call blocks the core until the firmware answers, at most mailbox_wait (1 s) for a
// whole request: these are calls for start-up, before an executor runs. A call beside live
// work would stop all of it; no form for that exists.
//
// The VideoCore does not snoop the ARM's caches: `Memory` (a DMA domain's memory policy, decision
// 0039: `clean` and `invalidate` over a byte span, `phys_of` a pointer) cleans the buffer before
// the call and invalidates it after. Unless `Memory` is `coherent` the buffer must be whole cache
// lines (machine::dma_line_bytes, 64): a write to other data in its first or last line, by an
// interrupt handler for one, would put the CPU's old copy over the answer. Any other buffer is
// refused before anything is sent (misaligned). Its bus address is its physical address plus
// `bus_offset`, from the device tree's `dma-ranges` (0xc0000000 on the BCM2837: the uncached alias
// of the first GiB).
//
// The calls follow the firmware's "Mailbox property interface" (the Raspberry Pi
// firmware wiki). Every answer is checked before it is believed: the tag's response bit and
// length (property_buffer::find), the id a call names echoed back, and the state a change
// asked for reached; otherwise firmware_error says what (refused: the firmware answered
// but did not do it).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/bcm2835/mailbox.hpp>
#include <vtr/machine/dma_lines.hpp>

namespace vtr::bcm2835 {

// What the firmware answered when it did not do what was asked.
enum class firmware_refusal : std::uint8_t {
  invalid_argument, // refused before sending: the request is malformed (rows past the OTP)
  no_device,        // no such power domain or clock (state bit 1, or a rate of 0)
  not_changed,      // the domain or clock did not reach the state asked for
  bad_answer,       // the answer names another id, or contradicts the request
};

// What happened and what to look at, in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(firmware_refusal why) noexcept {
  switch (why) {
  case firmware_refusal::invalid_argument:
    return "the firmware cannot be asked this: a number in the question is out of its range";
  case firmware_refusal::no_device:
    return "the board has no such device or clock";
  case firmware_refusal::not_changed:
    return "the firmware left the device or clock as it was";
  case firmware_refusal::bad_answer:
    return "the firmware's answer does not fit the question";
  }
  return "unknown error";
}

struct firmware_error {
  enum class kind : std::uint8_t { mailbox, property, refused } what;
  std::uint8_t code; // a mailbox_error, a property_error or a firmware_refusal
  [[nodiscard]] static firmware_error of(mailbox_error e) noexcept {
    return {kind::mailbox, static_cast<std::uint8_t>(e)};
  }
  [[nodiscard]] static firmware_error of(property_error e) noexcept {
    return {kind::property, static_cast<std::uint8_t>(e)};
  }
  [[nodiscard]] static firmware_error of(firmware_refusal e) noexcept {
    return {kind::refused, static_cast<std::uint8_t>(e)};
  }
  friend bool operator==(firmware_error, firmware_error) = default;
};

// The text of whichever of the three it is.
[[nodiscard]] constexpr const char* describe(firmware_error why) noexcept {
  switch (why.what) {
  case firmware_error::kind::mailbox:
    return describe(static_cast<mailbox_error>(why.code));
  case firmware_error::kind::property:
    return describe(static_cast<property_error>(why.code));
  case firmware_error::kind::refused:
    return describe(static_cast<firmware_refusal>(why.code));
  }
  return "unknown error";
}

struct memory_split {
  std::uint32_t base = 0, size = 0;
};

// A power domain's or a clock's state word: bit 0 on, bit 1 "no such device".
struct device_state {
  bool on = false;
  bool exists = true;
  [[nodiscard]] static constexpr device_state of(std::uint32_t w) noexcept {
    return {(w & 1u) != 0, (w & 2u) == 0};
  }
};

// The firmware's throttling state (GET_THROTTLED): bits 0 to 3 now, 16 to 19 since the
// sticky bits were last cleared.
struct throttle_state {
  std::uint32_t raw = 0;
  static constexpr std::uint32_t under_voltage_bit = 1u << 0, arm_capped_bit = 1u << 1,
                                 throttled_bit = 1u << 2, soft_limit_bit = 1u << 3,
                                 occurred_shift = 16;
  [[nodiscard]] constexpr bool under_voltage() const noexcept { return raw & under_voltage_bit; }
  [[nodiscard]] constexpr bool arm_capped() const noexcept { return raw & arm_capped_bit; }
  [[nodiscard]] constexpr bool throttled() const noexcept { return raw & throttled_bit; }
  [[nodiscard]] constexpr bool soft_temperature_limit() const noexcept {
    return raw & soft_limit_bit;
  }
  // The same four conditions, latched since the last clear.
  [[nodiscard]] constexpr std::uint32_t occurred() const noexcept {
    return (raw >> occurred_shift) & 0xfu;
  }
  // Any condition now or since the last clear.
  [[nodiscard]] constexpr bool any() const noexcept { return (raw & 0x000f000fu) != 0; }
};

// Customer OTP rows the firmware gives out (rows 36 to 43 of the OTP).
inline constexpr std::uint32_t customer_otp_rows = 8;

template <regs::bus B, class Memory, time::clock Clock = poll_clock>
class firmware {
public:
  // `buffer`: at least 16 words, in whole cache lines (above); `bus_offset`: bus address
  // minus physical address of RAM; `clock` bounds each request (mailbox.hpp).
  firmware(B mbox, std::span<std::uint32_t> buffer, std::uint64_t bus_offset,
           Clock clock = {}) noexcept
      : mb_(mbox, clock), buf_(buffer), bus_offset_(bus_offset) {}

  // --- several tags in one message ------------------------------------------------------
  // Starts a request: add tags to the buffer it returns, then send(). Refused while an
  // unanswered call still leaves the buffer the VideoCore's (abandoned), and always for a
  // buffer that shares a cache line (misaligned).
  std::expected<property_buffer*, firmware_error> begin() noexcept {
    if (!owns_lines())
      return std::unexpected(firmware_error::of(mailbox_error::misaligned));
    if (!mb_.reclaim())
      return std::unexpected(firmware_error::of(mailbox_error::abandoned));
    buf_.clear();
    return &buf_;
  }
  // Sends what begin() started; the answers are then in buffer() (find each tag).
  std::expected<void, firmware_error> send() noexcept {
    const auto bytes = std::as_writable_bytes(buf_.storage());
    Memory::clean(bytes);
    const auto r =
        mb_.call(property_channel, Memory::phys_of(buf_.storage().data()).value + bus_offset_);
    Memory::invalidate(bytes);
    if (!r)
      return std::unexpected(firmware_error::of(r.error()));
    return {};
  }
  [[nodiscard]] const property_buffer& buffer() const noexcept { return buf_; }
  // Takes another buffer, as the constructor's, for the next requests, and gives back the one that
  // it had: for a request that is longer than that. Refused (abandoned) like begin(), and then it
  // keeps the one that it has, which the VideoCore may still write.
  std::expected<std::span<std::uint32_t>, firmware_error>
  use(std::span<std::uint32_t> buffer) noexcept {
    if (!mb_.reclaim())
      return std::unexpected(firmware_error::of(mailbox_error::abandoned));
    const std::span<std::uint32_t> before = buf_.storage();
    buf_ = property_buffer(buffer);
    return before;
  }

  // --- one tag --------------------------------------------------------------------------
  // Its request words and room for `response_words`; the response's value.
  std::expected<std::span<const std::uint32_t>, firmware_error>
  query(std::uint32_t id, std::span<const std::uint32_t> value,
        std::size_t response_words) noexcept {
    auto b = begin();
    if (!b)
      return std::unexpected(b.error());
    if (!(*b)->add(id, value, response_words))
      return std::unexpected(firmware_error::of(property_error::no_room));
    if (auto s = send(); !s)
      return std::unexpected(s.error());
    const auto v = buf_.find(id, response_words);
    if (!v)
      return std::unexpected(firmware_error::of(v.error()));
    return *v;
  }

  std::expected<std::uint32_t, firmware_error> word(std::uint32_t id) noexcept {
    return query(id, {}, 1).transform([](auto v) { return v[0]; });
  }

  // --- the board ------------------------------------------------------------------------
  std::expected<std::uint32_t, firmware_error> board_revision() noexcept {
    return word(tag::board_revision);
  }
  std::expected<std::uint32_t, firmware_error> board_model() noexcept {
    return word(tag::board_model);
  }
  std::expected<std::uint64_t, firmware_error> board_serial() noexcept {
    return query(tag::board_serial, {}, 2).transform([](auto v) {
      return std::uint64_t{v[0]} | (std::uint64_t{v[1]} << 32);
    });
  }
  std::expected<std::uint32_t, firmware_error> firmware_revision() noexcept {
    return word(tag::firmware_revision);
  }
  std::expected<memory_split, firmware_error> arm_memory() noexcept {
    return split(tag::arm_memory);
  }
  std::expected<memory_split, firmware_error> vc_memory() noexcept { return split(tag::vc_memory); }
  // The six bytes of the board's MAC address, in network order.
  std::expected<std::array<std::uint8_t, 6>, firmware_error> mac_address() noexcept {
    return query(tag::mac_address, {}, 2).transform([](auto v) {
      std::array<std::uint8_t, 6> m{};
      for (unsigned i = 0; i < 6; ++i)
        m[i] = static_cast<std::uint8_t>(v[i / 4] >> (8 * (i % 4)));
      return m;
    });
  }
  // Customer OTP rows `first` to `first + out.size() - 1` (of customer_otp_rows) into
  // `out`; invalid_argument for rows past them or none, before anything is sent.
  std::expected<void, firmware_error> customer_otp(std::uint32_t first,
                                                   std::span<std::uint32_t> out) noexcept {
    if (out.empty() || first >= customer_otp_rows || out.size() > customer_otp_rows - first)
      return std::unexpected(firmware_error::of(firmware_refusal::invalid_argument));
    const auto n = static_cast<std::uint32_t>(out.size());
    const std::uint32_t req[] = {first, n};
    const auto v = query(tag::customer_otp, req, 2 + n);
    if (!v)
      return std::unexpected(v.error());
    if ((*v)[0] != first || (*v)[1] != n)
      return std::unexpected(firmware_error::of(firmware_refusal::bad_answer));
    for (std::uint32_t i = 0; i < n; ++i)
      out[i] = (*v)[2 + i];
    return {};
  }

  // --- clocks the firmware owns ---------------------------------------------------------
  // A clock's rate in Hz (clock_id); 0 for a clock the firmware does not have.
  std::expected<std::uint32_t, firmware_error> clock_rate(std::uint32_t clock) noexcept {
    return clock_word(tag::clock_rate, clock);
  }
  std::expected<std::uint32_t, firmware_error> max_clock_rate(std::uint32_t clock) noexcept {
    return clock_word(tag::max_clock_rate, clock);
  }
  std::expected<std::uint32_t, firmware_error> min_clock_rate(std::uint32_t clock) noexcept {
    return clock_word(tag::min_clock_rate, clock);
  }
  // What the clock measures at now (the firmware's counter), where it can measure it.
  std::expected<std::uint32_t, firmware_error> measured_clock_rate(std::uint32_t clock) noexcept {
    return clock_word(tag::measured_clock_rate, clock);
  }
  // Asks for `hz`; the rate the firmware set (it clamps to the clock's range), or
  // no_device for a clock it does not have (it answers 0). `skip_turbo`: do not raise the
  // other clocks' turbo settings with the ARM's.
  std::expected<std::uint32_t, firmware_error> set_clock_rate(std::uint32_t clock, std::uint32_t hz,
                                                              bool skip_turbo = false) noexcept {
    const std::uint32_t req[] = {clock, hz, skip_turbo ? 1u : 0u};
    const auto v = query(tag::set_clock_rate, req, 2);
    if (!v)
      return std::unexpected(v.error());
    if ((*v)[0] != clock)
      return std::unexpected(firmware_error::of(firmware_refusal::bad_answer));
    if ((*v)[1] == 0)
      return std::unexpected(firmware_error::of(firmware_refusal::no_device));
    return (*v)[1];
  }
  std::expected<device_state, firmware_error> clock_state(std::uint32_t clock) noexcept {
    const std::uint32_t req[] = {clock, 0};
    return state_of(tag::clock_state, req);
  }
  // Turns a clock on or off; refused unless the firmware reports the state asked for.
  std::expected<void, firmware_error> set_clock_state(std::uint32_t clock, bool on) noexcept {
    const std::uint32_t req[] = {clock, on ? 1u : 0u};
    return reached(state_of(tag::set_clock_state, req), on);
  }

  // --- power domains --------------------------------------------------------------------
  std::expected<device_state, firmware_error> power_state(std::uint32_t device) noexcept {
    const std::uint32_t req[] = {device, 0};
    return state_of(tag::power_state, req);
  }
  // Microseconds a domain takes to settle after it is turned on.
  std::expected<std::uint32_t, firmware_error> power_timing(std::uint32_t device) noexcept {
    const std::uint32_t req[] = {device, 0};
    const auto v = query(tag::power_timing, req, 2);
    if (!v)
      return std::unexpected(v.error());
    if ((*v)[0] != device)
      return std::unexpected(firmware_error::of(firmware_refusal::bad_answer));
    return (*v)[1];
  }
  // Powers a domain on or off, the firmware waiting for it to settle (bit 1 of the
  // request); refused when it has no such domain or the domain is not as asked after.
  std::expected<void, firmware_error> set_power_domain(std::uint32_t device, bool on) noexcept {
    const std::uint32_t req[] = {device, (on ? 1u : 0u) | 2u};
    return reached(state_of(tag::set_power_state, req), on);
  }
  // The raw form of set_power_domain: the state word the firmware reports after.
  std::expected<std::uint32_t, firmware_error> set_power(std::uint32_t device, bool on) noexcept {
    const std::uint32_t req[] = {device, (on ? 1u : 0u) | 2u};
    return query(tag::set_power_state, req, 2).transform([](auto v) { return v[1]; });
  }

  // --- temperature and throttling -------------------------------------------------------
  // The SoC temperature in thousandths of a degree Celsius.
  std::expected<std::uint32_t, firmware_error> temperature() noexcept {
    return id_word(tag::temperature, 0);
  }
  // The temperature at which the firmware starts throttling the clocks.
  std::expected<std::uint32_t, firmware_error> max_temperature() noexcept {
    return id_word(tag::max_temperature, 0);
  }
  // The throttling state. `clear` is the request word: the sticky (occurred) conditions to
  // clear after reading, as bits 0 to 3 (Linux's raspberrypi-hwmon sends 0xffff, all).
  std::expected<throttle_state, firmware_error> throttled(std::uint32_t clear = 0) noexcept {
    const std::uint32_t req[] = {clear};
    return query(tag::throttled, req, 1).transform([](auto v) { return throttle_state{v[0]}; });
  }

  mailbox<B, Clock>& channel() noexcept { return mb_; }

private:
  // Whether no cache line of the buffer holds anything else (the header comment).
  [[nodiscard]] bool owns_lines() const noexcept {
    if constexpr (Memory::coherent) {
      return true;
    } else {
      const auto words = buf_.answer();
      return (reinterpret_cast<std::uintptr_t>(words.data()) | words.size_bytes()) %
                 machine::dma_line_bytes ==
             0;
    }
  }
  std::expected<memory_split, firmware_error> split(std::uint32_t id) noexcept {
    return query(id, {}, 2).transform([](auto v) { return memory_split{v[0], v[1]}; });
  }
  std::expected<std::uint32_t, firmware_error> clock_word(std::uint32_t t,
                                                          std::uint32_t clock) noexcept {
    return id_word(t, clock);
  }
  // A tag whose request is [id] and whose answer is [id, value]: the value, with the id
  // checked.
  std::expected<std::uint32_t, firmware_error> id_word(std::uint32_t t, std::uint32_t id) noexcept {
    const std::uint32_t req[] = {id};
    const auto v = query(t, req, 2);
    if (!v)
      return std::unexpected(v.error());
    if ((*v)[0] != id)
      return std::unexpected(firmware_error::of(firmware_refusal::bad_answer));
    return (*v)[1];
  }
  std::expected<device_state, firmware_error>
  state_of(std::uint32_t t, std::span<const std::uint32_t> req) noexcept {
    const auto v = query(t, req, 2);
    if (!v)
      return std::unexpected(v.error());
    if ((*v)[0] != req[0])
      return std::unexpected(firmware_error::of(firmware_refusal::bad_answer));
    return device_state::of((*v)[1]);
  }
  static std::expected<void, firmware_error> reached(std::expected<device_state, firmware_error> s,
                                                     bool on) noexcept {
    if (!s)
      return std::unexpected(s.error());
    if (!s->exists)
      return std::unexpected(firmware_error::of(firmware_refusal::no_device));
    if (s->on != on)
      return std::unexpected(firmware_error::of(firmware_refusal::not_changed));
    return {};
  }
  mailbox<B, Clock> mb_;
  property_buffer buf_;
  std::uint64_t bus_offset_;
};

} // namespace vtr::bcm2835

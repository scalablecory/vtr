// The firmware's property channel as calls: one request per call, built in a buffer the
// caller owns (in memory the VideoCore reaches, 16-byte aligned), sent through the
// mailbox, answered in place.
//
// The VideoCore does not snoop the ARM's caches: `Memory` (a DMA domain's memory policy,
// decision 0039: `clean` and `invalidate` over a byte span, `phys_of` a pointer) cleans
// the buffer before the call and invalidates it after. Its bus address is its physical
// address plus `bus_offset`, from the device tree's `dma-ranges` (0xc0000000 on the
// BCM2837: the uncached alias of the first GiB).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vtr/bcm2835/mailbox.hpp>

namespace vtr::bcm2835 {

struct firmware_error {
  enum class kind : std::uint8_t { mailbox, property } what;
  std::uint8_t code; // a mailbox_error or a property_error
  [[nodiscard]] static firmware_error of(mailbox_error e) noexcept {
    return {kind::mailbox, static_cast<std::uint8_t>(e)};
  }
  [[nodiscard]] static firmware_error of(property_error e) noexcept {
    return {kind::property, static_cast<std::uint8_t>(e)};
  }
  friend bool operator==(firmware_error, firmware_error) = default;
};

struct memory_split {
  std::uint32_t base = 0, size = 0;
};

template <regs::bus B, class Memory>
class firmware {
public:
  // `buffer`: at least 16 words, 16-byte aligned; `bus_offset`: bus address minus
  // physical address of RAM.
  firmware(B mbox, std::span<std::uint32_t> buffer, std::uint64_t bus_offset) noexcept
      : mb_(mbox), buf_(buffer), bus_offset_(bus_offset) {}

  // One tag: its request words and room for `response_words`; the response's value.
  std::expected<std::span<const std::uint32_t>, firmware_error>
  query(std::uint32_t id, std::span<const std::uint32_t> value,
        std::size_t response_words) noexcept {
    // The buffer is reused: not while an unanswered call leaves it the VideoCore's.
    if (!mb_.reclaim())
      return std::unexpected(firmware_error::of(mailbox_error::abandoned));
    buf_.clear();
    if (!buf_.add(id, value, response_words))
      return std::unexpected(firmware_error::of(property_error::no_room));
    const auto bytes = std::as_writable_bytes(buf_.storage());
    Memory::clean(bytes);
    const auto r =
        mb_.call(property_channel, Memory::phys_of(buf_.storage().data()).value + bus_offset_);
    Memory::invalidate(bytes);
    if (!r)
      return std::unexpected(firmware_error::of(r.error()));
    const auto v = buf_.find(id, response_words);
    if (!v)
      return std::unexpected(firmware_error::of(v.error()));
    return *v;
  }

  std::expected<std::uint32_t, firmware_error> word(std::uint32_t id) noexcept {
    return query(id, {}, 1).transform([](auto v) { return v[0]; });
  }
  std::expected<std::uint32_t, firmware_error> board_revision() noexcept {
    return word(tag::board_revision);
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
  // A clock's rate in Hz (clock_id); 0 for a clock the firmware does not have.
  std::expected<std::uint32_t, firmware_error> clock_rate(std::uint32_t clock) noexcept {
    const std::uint32_t req[] = {clock};
    return query(tag::clock_rate, req, 2).transform([](auto v) { return v[1]; });
  }
  // Powers a firmware power domain on or off, waiting for it to settle; the state the
  // firmware reports after (bit 0 on, bit 1 no such device).
  std::expected<std::uint32_t, firmware_error> set_power(std::uint32_t device, bool on) noexcept {
    const std::uint32_t req[] = {device, (on ? 1u : 0u) | 2u};
    return query(tag::set_power_state, req, 2).transform([](auto v) { return v[1]; });
  }
  // The SoC temperature in thousandths of a degree Celsius.
  std::expected<std::uint32_t, firmware_error> temperature() noexcept {
    const std::uint32_t req[] = {0};
    return query(tag::temperature, req, 2).transform([](auto v) { return v[1]; });
  }

  mailbox<B>& channel() noexcept { return mb_; }

private:
  std::expected<memory_split, firmware_error> split(std::uint32_t id) noexcept {
    return query(id, {}, 2).transform([](auto v) { return memory_split{v[0], v[1]}; });
  }
  mailbox<B> mb_;
  property_buffer buf_;
  std::uint64_t bus_offset_;
};

} // namespace vtr::bcm2835

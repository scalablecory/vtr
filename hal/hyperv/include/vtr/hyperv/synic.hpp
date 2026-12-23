// The synthetic interrupt controller (SynIC): a virtual processor's sixteen synthetic
// interrupt sources (SINTs), each with a message slot and 2048 event flags in two pages the
// host writes. From the TLFS, "Inter-Partition Communication" and "Virtual Interrupt
// Controller".
//
// What the host writes is untrusted: a message is copied out of its slot before any field is
// looked at, and its length is checked against the slot.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/access.hpp>
#include <vtr/hyperv/features.hpp>
#include <vtr/hyperv/hypercall.hpp>

namespace vtr::hyperv {

inline constexpr unsigned interrupt_sources = 16;
inline constexpr std::size_t message_slot_bytes = 256;
inline constexpr unsigned event_flags_per_source = 2048;

// A message as received. `type` is never 0; the top bit set means the hypervisor sent it.
struct message {
  std::uint32_t type = 0;
  std::uint32_t payload_size = 0; // at most message_payload_max
  std::uint64_t origin = 0;       // the sending port's id, or partition for a hypervisor's
  std::byte bytes[message_payload_max] = {};

  [[nodiscard]] std::span<const std::byte> payload() const noexcept {
    return std::span(bytes).first(payload_size);
  }
};
// The type of the message a synthetic timer sends.
inline constexpr std::uint32_t timer_expired_message = 0x80000010;

// Decodes a copy of a message slot (HV_MESSAGE). Empty for a slot with no message (type 0)
// or a payload size over the slot's.
std::optional<message> decode_message(std::span<const std::byte, message_slot_bytes> slot) noexcept;

// One virtual processor's SynIC, enabled for as long as the object lives. Made, used and
// destroyed on its own core; take and take_events may not run in an interrupt handler as
// well as outside one.
template <partition_access Access = msr_access>
class basic_synic {
public:
  // Masks every source, then enables the controller with `messages` and `events` as its
  // pages, both cleared.
  // Throws: `invalid_argument` (`unsupported`) without the SynIC.
  basic_synic(const features& offered, page& messages, page& events, Access access = {})
      : access_(access), messages_(messages.bytes), events_(events.bytes) {
    offered.require(privilege::synic);
    // The firmware may have left the controller on, with pages and sources of its own.
    shut_down();
    // In place: a page{} to assign from would be 4 KiB of the caller's stack or frame.
    std::memset(messages.bytes, 0, sizeof messages.bytes);
    std::memset(events.bytes, 0, sizeof events.bytes);
    set_page(reg::message_page, address_of(messages) | page_enable);
    set_page(reg::event_page, address_of(events) | page_enable);
    access_.write(reg::synic_control, access_.read(reg::synic_control) | page_enable);
  }
  ~basic_synic() { shut_down(); }
  basic_synic(const basic_synic&) = delete;
  basic_synic& operator=(const basic_synic&) = delete;

  // Has `source` interrupt this core at `vector` (16 to 255), which the handler ends with an
  // ordinary EOI.
  void enable_source(unsigned source, std::uint8_t vector) noexcept {
    VTR_ASSERT(source < interrupt_sources && vector >= 16);
    access_.write(source_register(source),
                  (access_.read(source_register(source)) & source_reserved) | vector);
  }
  void mask_source(unsigned source) noexcept {
    VTR_ASSERT(source < interrupt_sources);
    access_.write(source_register(source),
                  (access_.read(source_register(source)) & source_reserved) | masked | no_vector);
  }

  // Takes the message in `source`'s slot, if any, and lets the host deliver the next. After an
  // interrupt, call until it returns nothing. A message whose size is not possible is dropped
  // and counted (malformed): the call returns nothing, and if another waits its interrupt
  // is on the way.
  [[nodiscard]] std::optional<message> take(unsigned source) noexcept {
    VTR_ASSERT(source < interrupt_sources);
    std::byte* const slot = messages_ + source * message_slot_bytes;
    auto* const type = reinterpret_cast<std::uint32_t*>(slot);
    if (__atomic_load_n(type, __ATOMIC_ACQUIRE) == 0)
      return std::nullopt;
    alignas(8) std::byte copy[message_slot_bytes];
    for (std::size_t at = 0; at < message_slot_bytes; at += 8)
      *reinterpret_cast<std::uint64_t*>(copy + at) =
          __atomic_load_n(reinterpret_cast<const std::uint64_t*>(slot + at), __ATOMIC_RELAXED);
    // Free the slot, and only then look whether the host found it full: it sets the flag and
    // tries again, so one side sees the other. The store must be visible before the load.
    __atomic_store_n(type, 0u, __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    constexpr std::size_t flags_at = 5;
    constexpr std::uint8_t message_pending = 1;
    if (__atomic_load_n(reinterpret_cast<const std::uint8_t*>(slot + flags_at), __ATOMIC_RELAXED) &
        message_pending)
      access_.write(reg::end_of_message, 0);
    auto decoded = decode_message(copy);
    if (!decoded)
      ++malformed_;
    return decoded;
  }

  // Clears `source`'s event flags and calls `each(flag)`, noexcept, for every one that was
  // set, lowest first. A flag set during the call is reported now or at the next.
  template <class Each>
  void take_events(unsigned source, Each&& each) noexcept {
    static_assert(noexcept(each(0u)), "an event is already cleared when `each` sees it");
    VTR_ASSERT(source < interrupt_sources);
    auto* const words =
        reinterpret_cast<std::uint64_t*>(events_ + source * (event_flags_per_source / 8));
    for (unsigned word = 0; word < event_flags_per_source / 64; ++word) {
      if (__atomic_load_n(words + word, __ATOMIC_RELAXED) == 0)
        continue;
      for (std::uint64_t set = __atomic_exchange_n(words + word, 0, __ATOMIC_ACQ_REL); set != 0;
           set &= set - 1)
        each(word * 64 + static_cast<unsigned>(std::countr_zero(set)));
    }
  }

  // Messages dropped for an impossible size.
  [[nodiscard]] std::uint64_t malformed() const noexcept { return malformed_; }

private:
  static constexpr std::uint64_t masked = 1u << 16;
  // Any legal vector: the masked source never raises it.
  static constexpr std::uint64_t no_vector = 0xff;
  // All but the vector, the mask, auto-EOI and polling: written back as read.
  static constexpr std::uint64_t source_reserved = ~std::uint64_t{0x700ff};

  static constexpr reg source_register(unsigned source) noexcept {
    return static_cast<reg>(static_cast<std::uint32_t>(reg::interrupt_source0) + source);
  }
  void set_page(reg which, std::uint64_t value) noexcept {
    access_.write(which, value | (access_.read(which) & page_reserved_bits));
  }
  void shut_down() noexcept {
    for (unsigned source = 0; source < interrupt_sources; ++source)
      mask_source(source);
    access_.write(reg::synic_control, access_.read(reg::synic_control) & ~page_enable);
    set_page(reg::message_page, 0);
    set_page(reg::event_page, 0);
  }

  [[no_unique_address]] Access access_;
  std::byte* messages_;
  std::byte* events_;
  std::uint64_t malformed_ = 0;
};
using synic = basic_synic<>;

// This virtual processor's index, by which the host names it.
// Throws: `invalid_argument` (`unsupported`) without the register.
template <partition_access Access = msr_access>
[[nodiscard]] std::uint32_t vp_index(const features& offered, Access access = {}) {
  offered.require(privilege::vp_index);
  return static_cast<std::uint32_t>(access.read(reg::vp_index));
}

} // namespace vtr::hyperv

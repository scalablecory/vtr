// Hypercalls: the page the hypervisor fills with its call sequence, and the two calls a
// guest makes to the host's ports, posting a message and signaling an event. From the TLFS,
// "Hypercall Interface", HvCallPostMessage and HvCallSignalEvent.
//
// post_message and signal_event take a `hypercall_port`: the page below in a guest, a host
// object in a test.
#pragma once

#include <concepts>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/access.hpp>
#include <vtr/hyperv/error.hpp>
#include <vtr/hyperv/features.hpp>

namespace vtr::hyperv {

// `call(control, input, output)` makes one hypercall and returns the result value, whose low
// 16 bits are the status (0: success). `input` is a physical address, or the first input
// value itself for a fast call; `output` likewise.
template <class P>
concept hypercall_port = requires(P& p, std::uint64_t v) {
  { p.call(v, v, v) } noexcept -> std::same_as<std::uint64_t>;
};

// The guest's identity, which the hypervisor wants before it enables hypercalls: the
// open-source form (bit 63) with OS type 0 (none is allocated to vtr) and vtr's version.
inline constexpr std::uint64_t guest_os_identity = 1ull << 63 | 0x0100ull << 16;

// The enabled hypercall page. One per partition, made on the boot core before other cores
// start (making a page executable changes a present mapping). Every core may call through
// it. The destructor disables it, unless the firmware locked it.
template <partition_access Access = msr_access>
class basic_hypercall_page {
public:
  // `code` is where the hypervisor puts its call sequence, unless the firmware enabled a
  // page and locked it: then that page is used and `code` is not touched.
  // Throws: `invalid_argument` (`unsupported`) without the hypercall privilege; `io_failure`
  // (`error::hypercall_page_refused`) if the page does not read back enabled.
  basic_hypercall_page(const features& offered, page& code, Access access = {}) : access_(access) {
    offered.require(privilege::hypercalls);
    access_.write(reg::guest_os_id, guest_os_identity);
    std::uint64_t state = access_.read(reg::hypercall);
    locked_ = (state & lock) != 0;
    if (!locked_) {
      access_.write(reg::hypercall, address_of(code) | (state & page_reserved_bits) | page_enable);
      state = access_.read(reg::hypercall);
    }
    if (!(state & page_enable))
      raise<io_failure>(error::hypercall_page_refused);
    address_ = state & ~std::uint64_t{0xfff};
    access_.make_executable(address_);
  }
  ~basic_hypercall_page() {
    if (!locked_)
      access_.write(reg::hypercall, access_.read(reg::hypercall) & ~page_enable);
  }
  basic_hypercall_page(const basic_hypercall_page&) = delete;
  basic_hypercall_page& operator=(const basic_hypercall_page&) = delete;

  // The specification's register assignment (RCX, RDX, R8, the result in RAX) is the
  // Microsoft calling convention's, so the page is called as a function of that type.
  std::uint64_t call(std::uint64_t control, std::uint64_t input,
                     std::uint64_t output) const noexcept {
    using entry = std::uint64_t(__attribute__((ms_abi))*)(std::uint64_t, std::uint64_t,
                                                          std::uint64_t) noexcept;
    return reinterpret_cast<entry>(address_)(control, input, output);
  }
  [[nodiscard]] std::uint64_t address() const noexcept { return address_; }

private:
  static constexpr std::uint64_t lock = 1u << 1;
  [[no_unique_address]] Access access_;
  std::uint64_t address_ = 0;
  bool locked_ = false; // by the firmware: the register no longer changes
};
using hypercall_page = basic_hypercall_page<>;

inline constexpr std::size_t message_payload_max = 240;

namespace detail {
inline constexpr std::uint16_t status_insufficient_buffers = 0x13;
inline constexpr std::uint64_t call_post_message = 0x5c, call_signal_event = 0x5d;
inline constexpr std::uint64_t fast_call = 1u << 16; // the input is in the registers

// Whether the hypervisor reads `bytes` of input at `address`: it wants them aligned to 8 and
// in one page, unused ones included (TLFS, "Hypercall Interface"). Hyper-V answers
// invalid_alignment to anything else; KVM does not look at the page.
constexpr bool input_readable(std::uint64_t address, std::uint64_t bytes) noexcept {
  return address % 8 == 0 && address / 4096 == (address + bytes - 1) / 4096;
}

// HvCallPostMessage's input. Aligned to its size, so on a stack it never crosses a page.
struct alignas(256) post_message_input {
  std::uint32_t connection = 0;
  std::uint32_t reserved = 0;
  std::uint32_t type = 0;
  std::uint32_t payload_size = 0;
  std::byte payload[message_payload_max] = {};
};
static_assert(sizeof(post_message_input) == 256);

constexpr error status_error(std::uint16_t status) noexcept {
  const auto code = static_cast<error>(status);
  switch (code) {
  case error::invalid_hypercall_code:
  case error::invalid_hypercall_input:
  case error::invalid_alignment:
  case error::invalid_parameter:
  case error::access_denied:
  case error::invalid_partition_state:
  case error::invalid_vp_index:
  case error::invalid_port_id:
  case error::invalid_connection_id:
  case error::invalid_synic_state:
    return code;
  default:
    return error::other_status;
  }
}

// HvCallPostMessage's status. The type and the payload's size can be posted. The input is on
// this call's own stack, so another core or an interrupt handler that posts has its own. Never
// inlined: Clang would put it in the frame of a coroutine that calls this, aligned to 64.
template <hypercall_port Port>
[[gnu::noinline]] std::uint16_t post_message_status(Port& port, std::uint32_t connection,
                                                    std::uint32_t type,
                                                    std::span<const std::byte> payload) noexcept {
  post_message_input input{.connection = connection,
                           .type = type,
                           .payload_size = static_cast<std::uint32_t>(payload.size())};
  if (!payload.empty())
    std::memcpy(input.payload, payload.data(), payload.size());
  const std::uint64_t address = checked_address(&input);
  VTR_ASSERT(input_readable(address, sizeof input));
  // The hypervisor reads the input through its address, which the compiler cannot see.
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  const auto status = static_cast<std::uint16_t>(port.call(call_post_message, address, 0));
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  return status;
}
} // namespace detail

// Posts a message to the port behind `connection`. False if the host has no buffer for it
// now: exhaustion is a value, and the caller tries again after a pause. The payload is read
// during the call only. The caller has the post_messages privilege (features::require).
// Throws: `invalid_argument` (`error::bad_message`) for a type of 0 or with the top bit set
// (the hypervisor's own) or a payload over message_payload_max; `io_failure` with the
// status for any other failure.
template <hypercall_port Port>
[[nodiscard]] bool post_message(Port& port, std::uint32_t connection, std::uint32_t type,
                                std::span<const std::byte> payload) {
  if (type == 0 || (type >> 31) != 0 || payload.size() > message_payload_max)
    raise<invalid_argument>(error::bad_message);
  const std::uint16_t status = detail::post_message_status(port, connection, type, payload);
  if (status == detail::status_insufficient_buffers)
    return false;
  if (status != 0)
    raise<io_failure>(detail::status_error(status));
  return true;
}

namespace detail {
// HvCallSignalEvent's status.
template <hypercall_port Port>
[[nodiscard]] std::uint16_t signal_event_status(Port& port, std::uint32_t connection,
                                                std::uint16_t flag) noexcept {
  return static_cast<std::uint16_t>(
      port.call(call_signal_event | fast_call, std::uint64_t{flag} << 32 | connection, 0));
}
} // namespace detail

// Sets event flag `flag` of the port behind `connection`. The caller has the signal_events
// privilege. Throws: `io_failure` with the status.
template <hypercall_port Port>
void signal_event(Port& port, std::uint32_t connection, std::uint16_t flag) {
  if (const auto status = detail::signal_event_status(port, connection, flag); status != 0)
    raise<io_failure>(detail::status_error(status));
}

} // namespace vtr::hyperv

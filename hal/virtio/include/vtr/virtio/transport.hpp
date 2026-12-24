// The transport concept: how a virtio driver reaches its device's registers. Implemented by
// the PCI transport (pci_transport.hpp) and by the simulated device model in tests.
#pragma once

#include <concepts>
#include <cstdint>
#include <vtr/core/address.hpp>

namespace vtr::virtio {

namespace status {
inline constexpr std::uint8_t acknowledge = 1, driver = 2, driver_ok = 4, features_ok = 8,
                              needs_reset = 64, failed = 128;
// No device's status: bits 4 and 5 are reserved (2.1). A PCI function that has left the bus
// reads so.
inline constexpr std::uint8_t absent = 0xff;
} // namespace status
namespace feature {
inline constexpr std::uint64_t version_1 = std::uint64_t{1} << 32;
inline constexpr std::uint64_t access_platform = std::uint64_t{1} << 33;
inline constexpr std::uint64_t net_mac = std::uint64_t{1} << 5;
inline constexpr std::uint64_t net_status = std::uint64_t{1} << 16;
inline constexpr std::uint64_t net_csum = std::uint64_t{1} << 0;       // device checksums tx
inline constexpr std::uint64_t net_guest_csum = std::uint64_t{1} << 1; // rx may be unchecked
inline constexpr std::uint64_t net_mrg_rxbuf = std::uint64_t{1} << 15; // mergeable rx buffers
inline constexpr std::uint64_t net_host_tso4 = std::uint64_t{1} << 11; // device segments TCPv4
inline constexpr std::uint64_t net_host_tso6 = std::uint64_t{1} << 12; // device segments TCPv6
inline constexpr std::uint64_t indirect_desc = std::uint64_t{1} << 28;
inline constexpr std::uint64_t ring_event_idx = std::uint64_t{1} << 29;
} // namespace feature
inline constexpr std::uint16_t no_vector = 0xffff;

template <class T>
concept transport = requires(T& t, std::uint16_t q, std::uint64_t a, dma_addr r, std::uint8_t s) {
  // Writes 0 to the status and waits, bounded, for it to read back 0 (VIRTIO 1.2 4.1.4.3.2);
  // false if the device did not finish resetting (it may still access its rings).
  { t.reset() } -> std::same_as<bool>;
  { t.status() } -> std::same_as<std::uint8_t>;
  t.set_status(s);
  { t.device_features() } -> std::same_as<std::uint64_t>;
  t.set_driver_features(a);
  { t.queue_max(q) } -> std::same_as<std::uint16_t>;
  // size, descriptor area, driver (avail) area, device (used) area (addresses as the
  // device sees them), MSI-X vector. The vector calls are false when the device did not
  // take the vector (VIRTIO 1.2 4.1.5.1.2).
  { t.setup_queue(q, q, r, r, r, q) } -> std::same_as<bool>;
  t.enable_queue(q);
  { t.set_config_vector(q) } -> std::same_as<bool>;
  t.notify(q);
  // Device configuration: each field read at its own width (VIRTIO 1.2 4.1.3.1); the
  // generation changes when the device changes the configuration (2.5).
  { t.config8(q) } -> std::same_as<std::uint8_t>;
  { t.config16(q) } -> std::same_as<std::uint16_t>;
  { t.config_generation() } -> std::same_as<std::uint8_t>;
  { t.isr() } -> std::same_as<std::uint8_t>;
};

// A transport that also reads 32-bit configuration fields (an aligned 32-bit access each;
// 64-bit fields are two of them under the generation check, VIRTIO 1.2 4.1.3.1, 2.5.1).
// virtio-blk needs it (capacity, blk_size, size_max).
template <class T>
concept wide_config_transport = transport<T> && requires(T& t, std::uint16_t off) {
  { t.config32(off) } -> std::same_as<std::uint32_t>;
};

// Ends the device's access to its rings and buffers, which may be released if this is true:
// the device is reset, or it is gone. A function that has left the bus does no DMA, and one
// that comes back was reset on the way, its queues and bus mastering off. It is taken for
// gone only when the wait of reset() is over: one that is slow to answer after a reset of
// its link reads all ones for a while too, then 0. False: it is there and may still write.
template <transport T>
[[nodiscard]] bool stop_device(T& device) noexcept {
  return device.reset() || device.status() == status::absent;
}

} // namespace vtr::virtio

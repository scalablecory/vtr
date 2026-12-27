// Virtio over PCI, modern interface (VIRTIO 1.2 section 4.1): finds the common, notify,
// ISR and device configuration structures through vendor capabilities, maps their BARs and
// accesses them as MMIO. MSI-X entries are programmed here too. Enabling a queue and
// kicking one are doorbells: each comes after a dma_wmb (decision 0095), so the ring
// memory written before is visible to the device first, as Linux's iowrite16 does.
#pragma once

#include <cstdint>
#include <type_traits>
#include <vtr/barrier/dma.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/machine/machine.hpp>
#include <vtr/pci/pci.hpp>
#include <vtr/virtio/transport.hpp>

namespace vtr::virtio {

inline constexpr std::uint16_t pci_vendor = 0x1af4;
inline constexpr std::uint16_t pci_device_net_transitional = 0x1000, pci_device_net_modern = 0x1041;
inline constexpr std::uint16_t pci_device_blk_transitional = 0x1001, pci_device_blk_modern = 0x1042;

// `Queues`: how many virtqueues the transport can set up and kick (each keeps its index
// and notify offset; 4 bytes apiece). A device with N queue pairs puts its control queue
// at index 2N whatever the driver uses, so the entries are looked up by index, not
// indexed by it; a queue past the capacity fails setup_queue rather than alias another's
// doorbell (M3 review M3A-1). pci_transport is one pair and its control queue.
template <std::uint16_t Queues>
class basic_pci_transport {
  static_assert(Queues >= 1);

public:
  // `bridge` takes each BAR range from bus to physical addresses (decision 0039); `map(phys,
  // size)` maps MMIO uncached and returns its address (machine::mmio_mapper). A structure
  // outside every bridge window, or one the mapper refuses, counts as a map failure and is
  // treated as absent.
  //
  // A structure must be where VIRTIO 1.2 says it is, or its registers would be read off
  // their boundary, which faults on Arm: the common (4.1.4.3.1) and device (4.1.4.6.1)
  // configurations at a multiple of 4; the notification structure at a multiple of 2, its
  // notify_off_multiplier 0 or a power of two from 2 up (4.1.4.4.1; the stricter rule there
  // is for VIRTIO_F_NOTIFICATION_DATA, not used here); the ISR byte anywhere (4.1.4.5). One
  // that is not is passed over, since a device may offer several of a type in its order of
  // preference (4.1.4). With no usable one of a type the driver reads, probe is false; for the
  // device configuration, which a device type may lack, only if one was offered. A
  // structure the driver does not use refuses nothing.
  //
  // One object may probe device after device: each probe forgets what the last one found, and
  // after a refused one the transport has no device (reset() is false, so a driver's init
  // fails). Shut the driver down first: a probe while a queue is set up panics, since that
  // device would go on writing to the driver's memory with nobody left to stop it.
  template <pci::config_access C, class Map>
    requires machine::mmio_mapper<std::remove_cvref_t<Map>>
  [[nodiscard]] bool probe(pci::device<C>& dev, const pci::host_bridge& bridge,
                           Map&& map) noexcept {
    begin();
    dev.set_command(0x6); // memory space + bus master
    return look_up(dev, bridge, map);
  }
  // The same, but the device gets no DMA: whatever had it before may have left it running, so the
  // caller resets it first, and then sets pci::cmd::bus_master. False too for a device that has
  // lost the addresses of its registers, as one that was pulled out and is back.
  template <pci::config_access C, class Map>
    requires machine::mmio_mapper<std::remove_cvref_t<Map>>
  [[nodiscard]] bool find(pci::device<C>& dev, const pci::host_bridge& bridge, Map&& map) noexcept {
    begin();
    dev.set_command(pci::cmd::intx_disable, pci::cmd::bus_master);
    for (unsigned i = 0; i < 6; ++i) {
      const pci::bar b = dev.read_bar(i);
      if (b.present() && b.memory && b.base.value == 0)
        return false;
      if (b.is64)
        ++i; // its upper half, which is no address by itself
    }
    dev.set_command(pci::cmd::memory);
    return look_up(dev, bridge, map);
  }

private:
  void begin() noexcept {
    VTR_ASSERT(used_ == 0);
    forget();
    map_failures_ = 0;
  }
  // The structures of a device that decodes memory, and its MSI-X table. Inline, so that a
  // program with one of the two callers has one function.
  template <pci::config_access C, class Map>
  [[gnu::always_inline]] bool look_up(pci::device<C>& dev, const pci::host_bridge& bridge,
                                      Map& map) noexcept {
    const auto map_bar = [&](const pci::bar& b, std::uint64_t off,
                             std::uint64_t size) -> volatile void* {
      const auto phys = bridge.to_phys(b.base + off, size);
      return phys ? map(*phys, size) : nullptr;
    };
    // Bounded: a capability list that loops has no last entry.
    unsigned seen = 0;
    bool misplaced_config = false;
    for (std::uint8_t c = dev.find_capability(pci::cap::vendor); c && seen < pci::max_capabilities;
         c = dev.find_capability(pci::cap::vendor, c), ++seen) {
      const std::uint8_t type = dev.read8(c + 3), bar_index = dev.read8(c + 4);
      const std::uint32_t off = dev.read32(c + 8);
      std::uint32_t len = dev.read32(c + 12);
      if (bar_index > 5 || (type < 1 || type > 4))
        continue;
      const pci::bar b = dev.read_bar(bar_index);
      if (!b.present() || !b.memory || std::uint64_t{off} + len > b.size)
        continue;
      // Only as much as the driver uses is mapped (4.1.4.1); longer structures are fine.
      // The notification structure's extent depends on the queues, so all of it is.
      const std::uint32_t need = type == 1   ? common_size
                                 : type == 3 ? 1
                                 : type == 4 ? device_max
                                             : len;
      if (len < (type == 4 ? 0 : need))
        continue; // too short for what we use
      const std::uint32_t mapped = len < need ? len : need;
      if (mapped == 0)
        continue; // nothing of it is used (a zero-length map is refused anyway)
      const std::uint32_t mult = type == 2 ? dev.read32(c + 16) : 0;
      if (!placed_well(type, off, mult)) { // passed over: another of its type may do
        if (type == 4)
          misplaced_config = true;
        continue;
      }
      auto* p = static_cast<volatile std::uint8_t*>(map_bar(b, off, mapped));
      if (p == nullptr) { // unreachable or not mapped: as if absent (a required one fails below)
        ++map_failures_;
        continue;
      }
      len = mapped;
      switch (type) {
      case 1:
        if (!common_)
          common_ = p;
        break;
      case 2:
        if (!notify_) {
          notify_ = p;
          notify_mult_ = mult;
          notify_len_ = len;
        }
        break;
      case 3:
        if (!isr_)
          isr_ = p;
        break;
      case 4:
        if (!device_) {
          device_ = p;
          device_len_ = len;
        }
        break;
      default:
        break;
      }
    }
    if (!common_ || !notify_ || !isr_ || (!device_ && misplaced_config)) {
      forget();
      return false;
    }
    if (dev.read_msix(msix_)) {
      const pci::bar tb = dev.read_bar(msix_.table_bar);
      if (msix_.table_fits(tb)) // else past its BAR, or in none: not this device's memory
        msix_table_ = static_cast<volatile std::uint32_t*>(
            map_bar(tb, msix_.table_offset, std::uint64_t{msix_.table_size} * 16));
      if (msix_table_) // unmapped: no MSI-X (the driver polls)
        dev.enable_msix(msix_, true);
      else
        ++map_failures_;
    }
    return true;
  }

public:
  // Structures or the MSI-X table that the mapper could not map in the last probe, which
  // treated them as absent.
  [[nodiscard]] unsigned map_failures() const noexcept { return map_failures_; }

  // Programs MSI-X table entry `entry`; false without MSI-X.
  // `address` is where the device writes, in its own view of memory.
  bool set_msix(unsigned entry, dma_addr address, std::uint32_t data) noexcept {
    if (!msix_table_ || entry >= msix_.table_size)
      return false;
    pci::write_msix_entry(msix_table_, entry, address.value, data);
    return true;
  }
  // The same with a line's message from a machine::interrupt_lines backend.
  bool set_msix(unsigned entry, machine::msi_message m) noexcept {
    return set_msix(entry, m.address, m.data);
  }

  // Bounded: a device that never reads back 0 is reported, not waited on forever. Each
  // read is an MMIO exit under a hypervisor (microseconds), so the bound is seconds. A reset
  // ends the device's queues, which are set up anew after it. False without a device, too,
  // and for one that is gone at the end of the wait (status::absent), whose queues are over.
  static constexpr std::uint32_t reset_polls = 1'000'000;
  bool reset() noexcept {
    if (!common_)
      return false;
    w8(20, 0);
    std::uint8_t now = 0;
    for (std::uint32_t i = 0; i < reset_polls; ++i)
      if ((now = r8(20)) == 0)
        break;
    if (now == 0 || now == status::absent)
      used_ = 0;
    return now == 0;
  }
  std::uint8_t status() noexcept { return r8(20); }
  void set_status(std::uint8_t s) noexcept { w8(20, s); }
  std::uint64_t device_features() noexcept {
    w32(0, 0);
    const std::uint64_t lo = r32(4);
    w32(0, 1);
    return lo | (std::uint64_t{r32(4)} << 32);
  }
  void set_driver_features(std::uint64_t f) noexcept {
    w32(8, 0);
    w32(12, static_cast<std::uint32_t>(f));
    w32(8, 1);
    w32(12, static_cast<std::uint32_t>(f >> 32));
  }
  std::uint16_t queue_max(std::uint16_t q) noexcept {
    w16(22, q);
    return r16(24);
  }
  // A vector outside the MSI-X table is not written; one the device refuses reads back as
  // NO_VECTOR (4.1.5.1.2.2). Either way the result is false. False, with nothing written,
  // for a queue past the transport's capacity (`Queues`).
  bool setup_queue(std::uint16_t q, std::uint16_t size, dma_addr desc, dma_addr driver,
                   dma_addr device, std::uint16_t vector) noexcept {
    queue_entry* e = entry(q);
    if (e == nullptr) {
      if (used_ == Queues)
        return false;
      e = &queues_[used_++];
      e->index = q;
    }
    w16(22, q);
    w16(24, size);
    const std::uint16_t v = vector_in_table(vector) ? vector : no_vector;
    w16(26, v);
    w64(32, desc.value);
    w64(40, driver.value);
    w64(48, device.value);
    e->notify_off = r16(30);
    return v == vector && r16(26) == vector;
  }
  void enable_queue(std::uint16_t q) noexcept {
    w16(22, q);
    barrier::dma_wmb(); // the zeroed rings before the device may use them
    w16(28, 1);
  }
  bool set_config_vector(std::uint16_t vector) noexcept {
    const std::uint16_t v = vector_in_table(vector) ? vector : no_vector;
    w16(16, v);
    return v == vector && r16(16) == vector;
  }
  // A queue that was not set up is not kicked.
  void notify(std::uint16_t q) noexcept {
    const queue_entry* e = entry(q);
    if (e == nullptr)
      return;
    const std::uint64_t off = std::uint64_t{e->notify_off} * notify_mult_;
    if (off + 2 <= notify_len_) {
      barrier::dma_wmb(); // the avail index before the kick
      *reinterpret_cast<volatile std::uint16_t*>(notify_ + off) = q;
    }
  }
  std::uint8_t config8(std::uint16_t off) noexcept {
    return device_ && off < device_len_ ? device_[off] : 0;
  }
  std::uint16_t config16(std::uint16_t off) noexcept { // `off` even: an aligned 16-bit read
    return device_ && off + 2u <= device_len_
               ? *reinterpret_cast<volatile std::uint16_t*>(device_ + off)
               : 0;
  }
  // `off` a multiple of 4: an aligned 32-bit read, as 32- and 64-bit fields need
  // (VIRTIO 1.2 4.1.3.1).
  std::uint32_t config32(std::uint16_t off) noexcept {
    return device_ && off + 4u <= device_len_
               ? *reinterpret_cast<volatile std::uint32_t*>(device_ + off)
               : 0;
  }
  std::uint8_t config_generation() noexcept { return r8(21); }
  std::uint8_t isr() noexcept { return *isr_; }

private:
  static constexpr std::uint32_t common_size = 56; // through queue_device (4.1.4.3)
  static constexpr std::uint32_t device_max = 64;
  // Whether a structure's offset (and the notification structure's multiplier) is one the
  // specification allows: see probe().
  static constexpr bool placed_well(std::uint8_t type, std::uint32_t off,
                                    std::uint32_t multiplier) noexcept {
    const std::uint32_t boundary = type == 3 ? 1 : type == 2 ? 2 : 4;
    return off % boundary == 0 && multiplier != 1 && (multiplier & (multiplier - 1)) == 0;
  }
  // No device: what probe found of one is gone, its MSI-X table included.
  void forget() noexcept {
    common_ = notify_ = isr_ = device_ = nullptr;
    msix_table_ = nullptr;
  }
  struct queue_entry {
    std::uint16_t index = 0, notify_off = 0;
  };
  queue_entry* entry(std::uint16_t q) noexcept {
    for (std::uint16_t i = 0; i < used_; ++i)
      if (queues_[i].index == q)
        return &queues_[i];
    return nullptr;
  }
  bool vector_in_table(std::uint16_t v) const noexcept {
    return v == no_vector || (msix_table_ && v < msix_.table_size);
  }
  std::uint8_t r8(unsigned o) noexcept { return common_[o]; }
  std::uint16_t r16(unsigned o) noexcept {
    return *reinterpret_cast<volatile std::uint16_t*>(common_ + o);
  }
  std::uint32_t r32(unsigned o) noexcept {
    return *reinterpret_cast<volatile std::uint32_t*>(common_ + o);
  }
  void w8(unsigned o, std::uint8_t v) noexcept { common_[o] = v; }
  void w16(unsigned o, std::uint16_t v) noexcept {
    *reinterpret_cast<volatile std::uint16_t*>(common_ + o) = v;
  }
  void w32(unsigned o, std::uint32_t v) noexcept {
    *reinterpret_cast<volatile std::uint32_t*>(common_ + o) = v;
  }
  void w64(unsigned o, std::uint64_t v) noexcept {
    w32(o, static_cast<std::uint32_t>(v));
    w32(o + 4, static_cast<std::uint32_t>(v >> 32));
  }

  volatile std::uint8_t* common_ = nullptr;
  volatile std::uint8_t* notify_ = nullptr;
  volatile std::uint8_t* isr_ = nullptr;
  volatile std::uint8_t* device_ = nullptr;
  std::uint32_t notify_mult_ = 0, notify_len_ = 0, device_len_ = 0;
  queue_entry queues_[Queues]{};
  std::uint16_t used_ = 0; // entries of queues_: the queues set up since the last reset
  pci::msix_info msix_{};
  volatile std::uint32_t* msix_table_ = nullptr;
  unsigned map_failures_ = 0;
};

// One queue pair and the control queue.
using pci_transport = basic_pci_transport<3>;
static_assert(transport<pci_transport>);
static_assert(wide_config_transport<pci_transport>);

} // namespace vtr::virtio

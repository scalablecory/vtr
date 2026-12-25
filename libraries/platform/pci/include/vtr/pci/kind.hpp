// What a PCI function is: the class code of its header, by name (PCI Code and ID Assignment
// Specification 1.11). A name may leave open what is behind it: `kind::ethernet` is any
// programming interface, `kind::storage` any disk controller.
//
//   device.is(pci::kind::nvme)
//   pc.first(pci::kind::ethernet)        // a kind is a match for host::all and host::first
//   describe(device.kind())              // "NVMe disk"
//
// There is no `==`: with a name that leaves something open it would be true or false for a
// reason that the line does not show. `is` says which side is the name.
#pragma once

#include <cstdint>

namespace vtr::pci {

// A function's class code, or a name for some of them.
struct kind {
  std::uint32_t code = 0;            // class, subclass and programming interface, a byte each
  std::uint32_t known = 0x00ff'ffff; // the bits of it that count

  // Whether this function's kind is `name`, or one of those that `name` leaves open.
  [[nodiscard]] constexpr bool is(const kind& name) const noexcept {
    return (known & name.known) == name.known && ((code ^ name.code) & name.known) == 0;
  }
  // For host::all and host::first.
  template <class Device>
  [[nodiscard]] constexpr bool operator()(const Device& device) const noexcept {
    return device.kind().is(*this);
  }

  // Every function.
  static const kind any;
  // Storage: any, and by what the program speaks to it.
  static const kind storage, scsi, ide, raid, ahci, nvme;
  // Networks: any, and Ethernet cards.
  static const kind network, ethernet;
  static const kind display, audio;
  // Bridges: any, the machine's own, to an ISA bus, and to another PCI bus (a slot is one).
  static const kind bridge, host_bridge, isa_bridge, pci_bridge;
  static const kind serial_port, sd_host;
  // USB controllers: any, and by their interface.
  static const kind usb, uhci, ohci, ehci, xhci;
};

inline constexpr kind kind::any{0, 0};
inline constexpr kind kind::storage{0x01'0000, 0xff'0000};
inline constexpr kind kind::scsi{0x01'0000, 0xff'ff00};
inline constexpr kind kind::ide{0x01'0100, 0xff'ff00};
inline constexpr kind kind::raid{0x01'0400, 0xff'ff00};
inline constexpr kind kind::ahci{0x01'0601};
inline constexpr kind kind::nvme{0x01'0802};
inline constexpr kind kind::network{0x02'0000, 0xff'0000};
inline constexpr kind kind::ethernet{0x02'0000, 0xff'ff00};
inline constexpr kind kind::display{0x03'0000, 0xff'0000};
inline constexpr kind kind::audio{0x04'0300, 0xff'ff00};
inline constexpr kind kind::bridge{0x06'0000, 0xff'0000};
inline constexpr kind kind::host_bridge{0x06'0000, 0xff'ff00};
inline constexpr kind kind::isa_bridge{0x06'0100, 0xff'ff00};
inline constexpr kind kind::pci_bridge{0x06'0400, 0xff'ff00};
inline constexpr kind kind::serial_port{0x07'0000, 0xff'ff00};
inline constexpr kind kind::sd_host{0x08'0500, 0xff'ff00};
inline constexpr kind kind::usb{0x0c'0300, 0xff'ff00};
inline constexpr kind kind::uhci{0x0c'0300};
inline constexpr kind kind::ohci{0x0c'0310};
inline constexpr kind kind::ehci{0x0c'0320};
inline constexpr kind kind::xhci{0x0c'0330};

// The kind in a few words: the narrowest name above that fits, or "device of another kind".
[[nodiscard]] constexpr const char* describe(const kind& what) noexcept {
  struct name {
    kind of;
    const char* text;
  };
  constexpr name names[] = {
      {kind::ahci, "SATA controller"},
      {kind::nvme, "NVMe disk"},
      {kind::scsi, "SCSI controller"},
      {kind::ide, "IDE controller"},
      {kind::raid, "RAID controller"},
      {kind::storage, "storage"},
      {kind::ethernet, "Ethernet card"},
      {kind::network, "network card"},
      {kind::display, "display"},
      {kind::audio, "audio"},
      {kind::host_bridge, "host bridge"},
      {kind::isa_bridge, "ISA bridge"},
      {kind::pci_bridge, "PCI bridge"},
      {kind::bridge, "bridge"},
      {kind::serial_port, "serial port"},
      {kind::sd_host, "SD host"},
      {kind::xhci, "USB controller (xHCI)"},
      {kind::ehci, "USB controller (EHCI)"},
      {kind::ohci, "USB controller (OHCI)"},
      {kind::uhci, "USB controller (UHCI)"},
      {kind::usb, "USB controller"},
  };
  for (const name& each : names)
    if (what.is(each.of))
      return each.text;
  return "device of another kind";
}

} // namespace vtr::pci

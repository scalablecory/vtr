// The parts of the eXtensible Host Controller Interface 1.2 (Intel, 2019) the driver
// speaks, as constants and small encoders: the capability, operational, runtime and
// doorbell registers (chapter 5), the extended capabilities it reads (7.1 legacy support,
// 7.2 supported protocol), TRBs (6.4) and the slot, endpoint and input contexts (6.2).
// Everything the controller writes (event TRBs, output contexts) is device input:
// `parse_event` takes any 16 bytes and says what they are, never trusting a field to be in
// range; the driver checks every slot ID, endpoint ID and pointer against its own state.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vtr/usb/usb.hpp>

namespace vtr::xhci {

// --- registers (chapter 5) ------------------------------------------------------------------
namespace cap { // from the BAR's base
inline constexpr std::uint32_t caplength = 0x00, hcsparams1 = 0x04, hcsparams2 = 0x08,
                               hcsparams3 = 0x0c, hccparams1 = 0x10, dboff = 0x14, rtsoff = 0x18,
                               hccparams2 = 0x1c;
inline constexpr std::uint32_t bytes = 0x20; // the registers above
} // namespace cap
namespace op { // from the base plus CAPLENGTH
inline constexpr std::uint32_t usbcmd = 0x00, usbsts = 0x04, pagesize = 0x08, dnctrl = 0x14,
                               crcr = 0x18, dcbaap = 0x30, config = 0x38, ports = 0x400,
                               port_stride = 0x10, portsc = 0x0;
}
namespace rt { // from the base plus RTSOFF; interrupter n at 0x20 + 32 n
inline constexpr std::uint32_t mfindex = 0x00, interrupter = 0x20, stride = 0x20, iman = 0x00,
                               imod = 0x04, erstsz = 0x08, erstba = 0x10, erdp = 0x18;
}

namespace bits {
// HCSPARAMS1/2, HCCPARAMS1 (5.3.3 to 5.3.6).
constexpr unsigned max_slots(std::uint32_t v) noexcept { return v & 0xff; }
constexpr unsigned max_intrs(std::uint32_t v) noexcept { return (v >> 8) & 0x7ff; }
constexpr unsigned max_ports(std::uint32_t v) noexcept { return v >> 24; }
constexpr unsigned erst_max(std::uint32_t v) noexcept { return 1u << ((v >> 4) & 0xf); }
constexpr unsigned scratchpads(std::uint32_t v) noexcept {
  return (((v >> 21) & 0x1f) << 5) | ((v >> 27) & 0x1f);
}
inline constexpr std::uint32_t hcc_ac64 = 1u << 0, hcc_csz = 1u << 2, hcc_ppc = 1u << 3;
constexpr std::uint32_t xecp(std::uint32_t hcc) noexcept { return (hcc >> 16) * 4; }

// USBCMD, USBSTS (5.4.1, 5.4.2).
inline constexpr std::uint32_t cmd_run = 1u << 0, cmd_hcrst = 1u << 1, cmd_inte = 1u << 2,
                               cmd_hsee = 1u << 3;
inline constexpr std::uint32_t sts_hch = 1u << 0, sts_hse = 1u << 2, sts_eint = 1u << 3,
                               sts_pcd = 1u << 4, sts_sre = 1u << 10, sts_cnr = 1u << 11,
                               sts_hce = 1u << 12;
// The USBSTS bits a write of 1 clears.
inline constexpr std::uint32_t sts_w1c = sts_hse | sts_eint | sts_pcd | sts_sre;
inline constexpr std::uint64_t crcr_rcs = 1u << 0, crcr_cs = 1u << 1, crcr_ca = 1u << 2,
                               crcr_crr = 1u << 3;

// PORTSC (5.4.8).
inline constexpr std::uint32_t portsc_ccs = 1u << 0, portsc_ped = 1u << 1, portsc_oca = 1u << 3,
                               portsc_pr = 1u << 4, portsc_pls_shift = 5, portsc_pp = 1u << 9,
                               portsc_speed_shift = 10, portsc_pic_mask = 3u << 14,
                               portsc_lws = 1u << 16, portsc_csc = 1u << 17, portsc_pec = 1u << 18,
                               portsc_wrc = 1u << 19, portsc_occ = 1u << 20, portsc_prc = 1u << 21,
                               portsc_plc = 1u << 22, portsc_cec = 1u << 23,
                               portsc_wake_mask = 7u << 25, portsc_wpr = 1u << 31;
inline constexpr std::uint32_t portsc_changes =
    portsc_csc | portsc_pec | portsc_wrc | portsc_occ | portsc_prc | portsc_plc | portsc_cec;
// The bits a PORTSC write keeps by writing them back as read; every other bit is written
// 0 (PED is RW1C: a 1 disables the port; PR and WPR start resets; the changes clear).
inline constexpr std::uint32_t portsc_preserve = portsc_pp | portsc_pic_mask | portsc_wake_mask;
constexpr unsigned port_speed(std::uint32_t portsc) noexcept { return (portsc >> 10) & 0xf; }

// IMAN, ERDP (5.5.2).
inline constexpr std::uint32_t iman_ip = 1u << 0, iman_ie = 1u << 1;
inline constexpr std::uint64_t erdp_ehb = 1u << 3;
} // namespace bits

// --- extended capabilities (7) ----------------------------------------------------------------
namespace ext {
inline constexpr std::uint8_t legacy = 1, protocol = 2;
// Their sizes; a protocol capability's PSI dwords follow it.
inline constexpr std::uint32_t legacy_bytes = 8, protocol_bytes = 16;
inline constexpr std::uint32_t bios_owned = 1u << 16, os_owned = 1u << 24;
// USBLEGCTLSTS: the SMI enables (bits 0, 4, 13 to 15) and the RW1C SMI status (29 to 31).
inline constexpr std::uint32_t legctl_smi_enables = 0xe011, legctl_smi_status = 0xe0000000;
} // namespace ext

// A Protocol Speed ID (7.2.1): the bit rate of PSIV `value`, PSIM x 1000^PSIE bits/s.
struct psi {
  std::uint8_t value = 0;
  std::uint64_t bits_per_second = 0;
};
constexpr psi parse_psi(std::uint32_t d) noexcept {
  std::uint64_t rate = d >> 16;
  for (unsigned e = (d >> 4) & 3; e > 0; --e)
    rate *= 1000;
  return {static_cast<std::uint8_t>(d & 0xf), rate};
}
// The USB speed of a bit rate (a PSI's): up to 1.5 Mb/s low, up to 12 full, up to 480
// high, faster super (5 Gb/s and up). Zero (an absent PSI) is full speed's default.
constexpr usb::speed speed_of_rate(std::uint64_t bps) noexcept {
  if (bps == 0)
    return usb::speed::full;
  if (bps <= 1'500'000)
    return usb::speed::low;
  if (bps <= 12'000'000)
    return usb::speed::full;
  if (bps <= 480'000'000)
    return usb::speed::high;
  return usb::speed::super;
}
// The default PSIVs (7.2.2.1.1, table 7-13), which the slot context's Speed field uses.
constexpr usb::speed default_speed(unsigned major, unsigned psiv) noexcept {
  if (major >= 3)
    return usb::speed::super;
  switch (psiv) {
  case 2:
    return usb::speed::low;
  case 3:
    return usb::speed::high;
  default:
    return usb::speed::full;
  }
}
constexpr std::uint32_t default_psiv(usb::speed s) noexcept {
  switch (s) {
  case usb::speed::low:
    return 2;
  case usb::speed::high:
    return 3;
  case usb::speed::super:
    return 4;
  default:
    return 1;
  }
}

// --- TRBs (6.4) -------------------------------------------------------------------------------
struct trb {
  std::uint64_t parameter = 0;
  std::uint32_t status = 0;
  std::uint32_t control = 0;
};
static_assert(sizeof(trb) == 16);

namespace trb_type {
inline constexpr std::uint8_t normal = 1, setup = 2, data = 3, status = 4, link = 6, no_op = 8,
                              enable_slot = 9, disable_slot = 10, address_device = 11,
                              configure_endpoint = 12, evaluate_context = 13, reset_endpoint = 14,
                              stop_endpoint = 15, set_tr_dequeue = 16, no_op_command = 23,
                              transfer_event = 32, command_completion = 33, port_status_change = 34,
                              host_controller_event = 37;
}
namespace ctl {
inline constexpr std::uint32_t cycle = 1u << 0, toggle_cycle = 1u << 1, ent = 1u << 1,
                               isp = 1u << 2, chain = 1u << 4, ioc = 1u << 5, idt = 1u << 6,
                               bsr = 1u << 9, dc = 1u << 9, tsp = 1u << 9, dir_in = 1u << 16,
                               ed = 1u << 2;
constexpr std::uint32_t type(std::uint8_t t) noexcept { return std::uint32_t{t} << 10; }
constexpr std::uint8_t type_of(std::uint32_t c) noexcept { return (c >> 10) & 0x3f; }
constexpr std::uint32_t slot(unsigned s) noexcept { return (s & 0xffu) << 24; }
constexpr std::uint32_t endpoint(unsigned dci) noexcept { return (dci & 31u) << 16; }
// The Setup Stage TRB's Transfer Type (6.4.1.2.1): no data, OUT data, IN data.
inline constexpr std::uint32_t trt_none = 0, trt_out = 2u << 16, trt_in = 3u << 16;
} // namespace ctl
// A transfer TRB's status: its length (17 bits), TD Size (the packets after it, at most 31)
// and interrupter 0.
constexpr std::uint32_t transfer_status(std::uint32_t length, std::uint32_t td_size) noexcept {
  return (length & 0x1ffff) | ((td_size > 31 ? 31 : td_size) << 17);
}
inline constexpr std::uint32_t max_trb_bytes = 64 * 1024; // and never across a 64 KiB line

// Completion codes (6.4.5).
namespace cc {
inline constexpr std::uint8_t invalid = 0, success = 1, data_buffer = 2, babble = 3,
                              transaction = 4, trb = 5, stall = 6, resource = 7, bandwidth = 8,
                              no_slots = 9, slot_not_enabled = 11, endpoint_not_enabled = 12,
                              short_packet = 13, parameter = 17, context_state = 19,
                              event_ring_full = 21, missed_service = 23, command_ring_stopped = 24,
                              command_aborted = 25, stopped = 26, stopped_length_invalid = 27,
                              stopped_short_packet = 28, split_transaction = 36;
}

// An event TRB as the driver reads it. `kind` is the TRB type; fields of other kinds read
// zero.
struct event {
  std::uint8_t kind = 0;
  std::uint8_t code = 0;       // completion code
  std::uint8_t slot = 0;       // transfer and command completion events
  std::uint8_t endpoint = 0;   // transfer events: the DCI
  std::uint8_t port = 0;       // port status change events
  bool event_data = false;     // transfer events: ED (parameter is an Event Data TRB's)
  std::uint32_t residue = 0;   // transfer events: bytes not moved (24 bits)
  std::uint32_t parameter = 0; // command completion: the completion parameter
  std::uint64_t pointer = 0;   // the TRB the event is about
};
constexpr event parse_event(const trb& t) noexcept {
  event e;
  e.kind = ctl::type_of(t.control);
  e.code = static_cast<std::uint8_t>(t.status >> 24);
  switch (e.kind) {
  case trb_type::transfer_event:
    e.pointer = t.parameter;
    e.residue = t.status & 0xffffff;
    e.slot = static_cast<std::uint8_t>(t.control >> 24);
    e.endpoint = (t.control >> 16) & 0x1f;
    e.event_data = (t.control & ctl::ed) != 0;
    break;
  case trb_type::command_completion:
    e.pointer = t.parameter & ~std::uint64_t{0xf};
    e.parameter = t.status & 0xffffff;
    e.slot = static_cast<std::uint8_t>(t.control >> 24);
    break;
  case trb_type::port_status_change:
    e.port = static_cast<std::uint8_t>(t.parameter >> 24);
    break;
  default:
    break;
  }
  return e;
}

// --- contexts (6.2) ---------------------------------------------------------------------------
// The driver writes contexts dword by dword, `stride` bytes apart (32, or 64 with CSZ).
namespace slot_ctx {
constexpr std::uint32_t dw0(std::uint32_t route, std::uint32_t psiv, bool mtt, bool hub,
                            unsigned entries) noexcept {
  return (route & 0xfffff) | (psiv << 20) | (mtt ? 1u << 25 : 0) | (hub ? 1u << 26 : 0) |
         (std::uint32_t{entries} << 27);
}
constexpr std::uint32_t dw1(unsigned root_port, unsigned ports) noexcept {
  return (std::uint32_t{root_port} << 16) | (std::uint32_t{ports} << 24);
}
constexpr std::uint32_t dw2(unsigned tt_slot, unsigned tt_port, unsigned ttt) noexcept {
  return tt_slot | (std::uint32_t{tt_port} << 8) | ((ttt & 3u) << 16);
}
constexpr unsigned state(std::uint32_t dw3) noexcept { return dw3 >> 27; }
inline constexpr unsigned enabled = 0, default_ = 1, addressed = 2, configured = 3;
} // namespace slot_ctx

namespace ep_ctx {
inline constexpr std::uint8_t isoch_out = 1, bulk_out = 2, interrupt_out = 3, control = 4,
                              isoch_in = 5, bulk_in = 6, interrupt_in = 7;
inline constexpr unsigned disabled = 0, running = 1, halted = 2, stopped = 3, error = 4;
constexpr unsigned state(std::uint32_t dw0) noexcept { return dw0 & 7; }
constexpr std::uint8_t type_of(usb::transfer_type t, usb::direction d) noexcept {
  switch (t) {
  case usb::transfer_type::control:
    return control;
  case usb::transfer_type::bulk:
    return d == usb::direction::in ? bulk_in : bulk_out;
  case usb::transfer_type::interrupt:
    return d == usb::direction::in ? interrupt_in : interrupt_out;
  default:
    return d == usb::direction::in ? isoch_in : isoch_out;
  }
}
// The Interval field (6.2.3.6): 125 us x 2^Interval. A full- or low-speed interrupt
// endpoint's bInterval counts 1 ms frames (1 to 255): the largest power of two of
// microframes not above it, 2^3 to 2^10; a high- or super-speed one's is already the
// exponent plus one (1 to 16). Bulk and control endpoints have none.
constexpr std::uint8_t interval(usb::transfer_type t, usb::speed s, std::uint8_t b) noexcept {
  if (t != usb::transfer_type::interrupt)
    return 0;
  if (s == usb::speed::high || s == usb::speed::super) {
    const unsigned v = b == 0 ? 1 : (b > 16 ? 16 : b);
    return static_cast<std::uint8_t>(v - 1);
  }
  const unsigned frames = b == 0 ? 1 : b;
  unsigned e = 3;
  while (e < 10 && (8u << (e - 2)) <= frames * 8u)
    ++e;
  return static_cast<std::uint8_t>(e);
}
constexpr std::uint32_t dw0(std::uint8_t interval, std::uint32_t esit_hi = 0) noexcept {
  return (std::uint32_t{interval} << 16) | (esit_hi << 24);
}
constexpr std::uint32_t dw1(std::uint8_t type, std::uint16_t max_packet,
                            unsigned cerr = 3) noexcept {
  return (cerr << 1) | (std::uint32_t{type} << 3) | (std::uint32_t{max_packet} << 16);
}
constexpr std::uint32_t dw4(std::uint16_t average, std::uint16_t esit_lo) noexcept {
  return average | (std::uint32_t{esit_lo} << 16);
}
} // namespace ep_ctx

// The Device Context Index of an endpoint (4.5.1): 1 for the control endpoint, 2n + 1 for
// IN endpoint n, 2n for OUT endpoint n.
constexpr unsigned dci_of(std::uint8_t endpoint, usb::direction d, usb::transfer_type t) noexcept {
  if (t == usb::transfer_type::control)
    return endpoint == 0 ? 1u : 2u * endpoint + 1u;
  return 2u * endpoint + (d == usb::direction::in ? 1u : 0u);
}

// The initial maximum packet size of the default control endpoint at a speed (USB 2.0
// 5.5.3: 8 for low speed; 64 for high speed; USB 3.2 9.6.6: 512 for super speed). Full
// speed's is the 8 every device's first packet holds.
constexpr std::uint16_t default_max_packet0(usb::speed s, std::uint16_t asked) noexcept {
  switch (s) {
  case usb::speed::high:
    return 64;
  case usb::speed::super:
    return 512;
  case usb::speed::low:
    return 8;
  default:
    return asked;
  }
}

} // namespace vtr::xhci

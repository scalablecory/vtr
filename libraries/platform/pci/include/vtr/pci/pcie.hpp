// PCI Express: the PCI Express capability (port type, link capabilities and status),
// error reporting (the status registers, the PCIe Device Status and Advanced Error
// Reporting), and the secondary bus reset of a bridge with its waits bounded, as a
// stepper a cooperative caller drives from its timer (or `reset_secondary_bus`, which
// blocks). References are to PCI Express Base 6.0.
#pragma once

#include <cstdint>
#include <optional>
#include <vtr/pci/pci.hpp>

namespace vtr::pci {

// Device/Port Type (7.5.3.2).
enum class port_type : std::uint8_t {
  endpoint = 0,
  legacy_endpoint = 1,
  root_port = 4,
  upstream_port = 5,
  downstream_port = 6,
  pcie_to_pci_bridge = 7,
  pci_to_pcie_bridge = 8,
  rc_endpoint = 9,
  rc_event_collector = 10,
};

namespace pcie_reg { // offsets inside the PCI Express capability (7.5.3)
inline constexpr std::uint8_t capabilities = 0x02, device_capabilities = 0x04,
                              device_control = 0x08, device_status = 0x0a, link_capabilities = 0x0c,
                              link_control = 0x10, link_status = 0x12, root_control = 0x1c,
                              root_capabilities = 0x1e;
}
namespace aer_reg { // offsets inside the AER extended capability (7.8.4)
inline constexpr std::uint16_t uncorrectable_status = 0x04, uncorrectable_mask = 0x08,
                               uncorrectable_severity = 0x0c, correctable_status = 0x10,
                               correctable_mask = 0x14, control = 0x18, header_log = 0x1c,
                               root_command = 0x2c, root_status = 0x30, source_id = 0x34;
}

// The PCI Express capability of a function: its offset and port type. Ports with a link
// below or above them have link registers; Root Complex integrated endpoints and event
// collectors have none.
struct pcie_info {
  std::uint8_t cap_offset = 0;
  port_type type = port_type::endpoint;
  std::uint8_t version = 0;
  [[nodiscard]] bool has_link() const noexcept {
    return type != port_type::rc_endpoint && type != port_type::rc_event_collector;
  }
  // A Downstream Port (root port or switch downstream port) leads to one link with one
  // device, number 0 (7.3.1: without ARI the others are not forwarded).
  [[nodiscard]] bool downstream() const noexcept {
    return type == port_type::root_port || type == port_type::downstream_port;
  }
};

template <config_access C>
std::optional<pcie_info> read_pcie(const device<C>& d) noexcept {
  const std::uint8_t c = d.find_capability(cap::pcie);
  if (!c)
    return std::nullopt;
  const std::uint16_t caps = d.read16(c + pcie_reg::capabilities);
  return pcie_info{c, static_cast<port_type>((caps >> 4) & 0xf),
                   static_cast<std::uint8_t>(caps & 0xf)};
}

// Link speeds are the encodings of Supported Link Speeds (7.5.3.6, 7.5.3.8): 1 is
// 2.5 GT/s up to 6 for 64 GT/s; 0 is unknown.
struct link_status {
  std::uint8_t speed = 0, width = 0;         // negotiated (Link Status)
  std::uint8_t max_speed = 0, max_width = 0; // what the port can do (Link Capabilities)
  bool training = false;                     // Link Training
  bool active = false;                       // Data Link Layer Link Active
  bool active_reporting = false;             // whether the port reports `active` (else it reads 0)
};
// Megatransfers a second of a speed encoding; 0 for one outside 1 to 6.
[[nodiscard]] constexpr std::uint32_t speed_mtps(std::uint8_t speed) noexcept {
  constexpr std::uint32_t t[] = {0, 2500, 5000, 8000, 16000, 32000, 64000};
  return speed < 7 ? t[speed] : 0;
}

// Nothing without a PCI Express capability or for a function with no link.
template <config_access C>
std::optional<link_status> read_link(const device<C>& d) noexcept {
  const auto p = read_pcie(d);
  if (!p || !p->has_link())
    return std::nullopt;
  const std::uint32_t cap = d.read32(p->cap_offset + pcie_reg::link_capabilities);
  const std::uint16_t st = d.read16(p->cap_offset + pcie_reg::link_status);
  link_status l;
  l.max_speed = static_cast<std::uint8_t>(cap & 0xf);
  l.max_width = static_cast<std::uint8_t>((cap >> 4) & 0x3f);
  l.active_reporting = cap & (1u << 20);
  l.speed = static_cast<std::uint8_t>(st & 0xf);
  l.width = static_cast<std::uint8_t>((st >> 4) & 0x3f);
  l.training = st & (1u << 11);
  l.active = st & (1u << 13);
  return l;
}

// --- error reporting ------------------------------------------------------------------------

// What a function has recorded: the status register's error bits (and a bridge's
// secondary status), the PCIe Device Status error bits (Correctable, Non-Fatal, Fatal,
// Unsupported Request: 7.5.3.5) and its AER registers where it has them. A root port's
// AER root registers name the function an error message came from.
struct error_report {
  std::uint16_t status = 0, secondary_status = 0; // status::errors bits
  std::uint16_t device_status = 0;                // bits 0 to 3
  std::uint16_t aer = 0;                          // the AER capability's offset; 0: none
  std::uint32_t uncorrectable = 0, severity = 0, correctable = 0;
  std::uint8_t first_error = 0; // First Error Pointer: the bit of `uncorrectable`
  std::uint32_t header[4]{};    // the TLP header logged with the first error
  bool root = false;            // a root port's (or event collector's) root registers read
  std::uint32_t root_status = 0;
  std::uint16_t correctable_source = 0, uncorrectable_source = 0; // a requester's bus/dev/fn

  [[nodiscard]] bool any() const noexcept {
    return status || secondary_status || device_status || uncorrectable || correctable ||
           (root_status & 0x7f);
  }
  // An uncorrectable error its severity register makes fatal.
  [[nodiscard]] bool fatal() const noexcept { return (uncorrectable & severity) != 0; }
};
// The requester an AER source ID names.
[[nodiscard]] constexpr address source_address(std::uint16_t id) noexcept {
  return {static_cast<std::uint8_t>(id >> 8), static_cast<std::uint8_t>((id >> 3) & 0x1f),
          static_cast<std::uint8_t>(id & 7)};
}

template <config_access C>
error_report read_errors(const device<C>& d) noexcept {
  error_report r;
  r.status = d.read16(reg::status) & status::errors;
  if (d.header_type() == 1)
    r.secondary_status = d.read16(reg::secondary_status) & status::errors;
  const auto p = read_pcie(d);
  if (p)
    r.device_status = d.read16(p->cap_offset + pcie_reg::device_status) & 0xf;
  const std::uint16_t a = p ? d.find_ext_capability(ext_cap::aer) : 0;
  if (!a)
    return r;
  r.aer = a;
  r.uncorrectable = d.read32(a + aer_reg::uncorrectable_status);
  r.severity = d.read32(a + aer_reg::uncorrectable_severity);
  r.correctable = d.read32(a + aer_reg::correctable_status);
  r.first_error = static_cast<std::uint8_t>(d.read32(a + aer_reg::control) & 0x1f);
  for (unsigned i = 0; i < 4; ++i)
    r.header[i] = d.read32(static_cast<std::uint16_t>(a + aer_reg::header_log + 4 * i));
  if (p->type == port_type::root_port || p->type == port_type::rc_event_collector) {
    r.root = true;
    r.root_status = d.read32(a + aer_reg::root_status);
    const std::uint32_t src = d.read32(a + aer_reg::source_id);
    r.correctable_source = static_cast<std::uint16_t>(src);
    r.uncorrectable_source = static_cast<std::uint16_t>(src >> 16);
  }
  return r;
}

// Clears what `r` read (every register is write-1-to-clear): an error that arrived after
// the read stays recorded for the next one.
template <config_access C>
void clear_errors(device<C>& d, const error_report& r) noexcept {
  if (r.status)
    d.write16(reg::status, r.status);
  if (r.secondary_status) // the I/O base and limit share its dword: written back as read
    d.write16(reg::secondary_status, r.secondary_status);
  if (const auto p = read_pcie(d); p && r.device_status) // Device Control: written back
    d.write16(p->cap_offset + pcie_reg::device_status, r.device_status);
  if (!r.aer)
    return;
  if (r.uncorrectable)
    d.write32(r.aer + aer_reg::uncorrectable_status, r.uncorrectable);
  if (r.correctable)
    d.write32(r.aer + aer_reg::correctable_status, r.correctable);
  if (r.root && (r.root_status & 0x7f))
    d.write32(r.aer + aer_reg::root_status, r.root_status & 0x7f);
}

// Turns error reporting on (6.2.5): the PCIe Device Control's Correctable, Non-Fatal,
// Fatal and Unsupported Request Reporting Enables, so the function sends error messages;
// on a root port, the AER Root Error Command's three enables too, so a message received
// raises the port's interrupt (its MSI or INTx). On a bridge or port, Bridge Control's
// SERR# Enable too, without which it does not forward the error messages of the functions
// below it (7.5.1.3.13; QEMU drops them). False when it did not get what it asked for: a
// function without a PCIe capability records nothing, and a root port or event collector
// without AER has no interrupt for the messages it receives (the rest is on, and
// read_errors shows what each function recorded). An endpoint or switch port without AER
// sends its messages all the same (6.2.1), so that is true.
template <config_access C>
bool enable_error_reporting(device<C>& d) noexcept {
  const auto p = read_pcie(d);
  if (!p)
    return false;
  const unsigned ctl = p->cap_offset + pcie_reg::device_control;
  // Device Status (the dword's other half) is write-1-to-clear: written as zero.
  d.write16(ctl, static_cast<std::uint16_t>(d.read16(ctl) | 0xf), 0xf);
  if (d.header_type() == 1)
    d.write16(reg::bridge_control,
              static_cast<std::uint16_t>(d.read16(reg::bridge_control) | bridge_ctl::serr));
  if (p->type == port_type::root_port || p->type == port_type::rc_event_collector) {
    const auto a = d.find_ext_capability(ext_cap::aer);
    if (!a)
      return false;
    d.write32(a + aer_reg::root_command, d.read32(a + aer_reg::root_command) | 7);
  }
  return true;
}

// --- secondary bus reset ----------------------------------------------------------------------

// The waits of a secondary bus reset, in microseconds. The defaults are the specification's
// bounds; a test or a platform with a reason may shorten or lengthen them.
struct reset_timing {
  // Secondary Bus Reset held (PCI-to-PCI Bridge 1.2, 3.2.5.17: at least Trst, 1 ms).
  std::uint32_t assert_us = 2'000;
  // From the end of reset (or, on a port faster than 5 GT/s, from the link coming up) to
  // the first configuration request: 100 ms (6.6.1).
  std::uint32_t settle_us = 100'000;
  // Behind a conventional PCI bridge: Trhfa, 2^25 clocks (1 s at 33 MHz; PCI 3.0, 4.3.2).
  std::uint32_t conventional_settle_us = 1'000'000;
  // For the link to report Data Link Layer Link Active again (a port that reports it).
  std::uint32_t link_us = 1'000'000;
  // For the device to answer with something other than a retry (6.6.1: 1.0 s).
  std::uint32_t ready_us = 1'000'000;
  std::uint32_t poll_us = 1'000; // between checks of the link and of the device
};

enum class reset_state : std::uint8_t {
  asserting, // Secondary Bus Reset is set
  link,      // waiting for the link to come back
  settling,  // the wait before the first configuration request
  ready,     // polling device 0 of the secondary bus until it answers
  done,      // device 0 answers (a conventional bus: the settle time has passed)
  no_device, // the port reported no link before the reset, and none after the settle
  link_down, // the link was up before the reset and did not come back within link_us
  timed_out, // device 0 was still absent() after ready_us: no answer, a retry, or vendor 0
  // Of reset_below (reset.hpp) alone, which has then reset nothing.
  no_port, // the function is no bridge
  no_room, // more functions behind the port than the storage has room for
};
// `state` in words for the person who runs the program.
[[nodiscard]] constexpr const char* describe(reset_state state) noexcept {
  switch (state) {
  case reset_state::done:
    return "it answers";
  case reset_state::no_device:
    return "no link, and there was none before";
  case reset_state::link_down:
    return "the link did not come back";
  case reset_state::timed_out:
    return "it never got ready";
  case reset_state::no_port:
    return "there is no port to reset";
  case reset_state::no_room:
    return "more devices behind the port than there is room to remember: nothing was reset";
  case reset_state::asserting:
  case reset_state::link:
  case reset_state::settling:
  case reset_state::ready:
    break;
  }
  return "the reset is still going on";
}

// The CRS Software Visibility of the root port `port`, where it offers it: on, a function
// that is not ready after a reset reads as vendor 0001 rather than stalling the read. On
// from the construction until put_back(), which restores Root Control.
template <config_access C>
class retry_visibility {
public:
  explicit retry_visibility(device<C> port) noexcept : port_(port) {
    if (const auto p = read_pcie(port_);
        p && p->type == port_type::root_port &&
        (port_.read16(p->cap_offset + pcie_reg::root_capabilities) & 1)) {
      cap_ = p->cap_offset;
      root_control_ = port_.read16(cap_ + pcie_reg::root_control);
      port_.write16(cap_ + pcie_reg::root_control,
                    static_cast<std::uint16_t>(root_control_ | (1u << 4)));
    }
  }
  void put_back() noexcept {
    if (cap_)
      port_.write16(cap_ + pcie_reg::root_control, root_control_);
    cap_ = 0;
  }

private:
  device<C> port_;
  std::uint16_t root_control_ = 0; // as found
  std::uint8_t cap_ = 0;           // its PCI Express capability; 0: nothing to put back
};

// Resets everything below a bridge (its secondary bus and every bus under it): sets the
// bridge control's Secondary Bus Reset, holds it, clears it and waits as 6.6.1 requires.
// Below a PCIe downstream port (a root port or a switch's downstream port) it then polls
// device 0 of the secondary bus until it answers; a conventional secondary bus (a PCI
// bridge, a PCIe-to-PCI bridge) is ready after Trhfa, with no device to poll (conventional
// PCI has no retry status). Every wait is bounded; `poll` says when to call again. While
// waiting it enables the root port's CRS Software Visibility where the port offers it (a
// function not ready then reads 0001 rather than stalling the read), and restores Root
// Control when finished. Configuration below the bridge is lost (bus numbers of bridges
// under it, BARs, enables). `done` says that the next level is there, not what is behind
// a switch on it, which cannot be reached before the switch has its bus numbers again:
// subtree_restore (topology.hpp) programs everything again and waits for each level.
// Times are microseconds of any monotonic clock.
template <config_access C>
class secondary_reset {
public:
  secondary_reset(device<C> bridge, std::uint64_t now_us, reset_timing t = {}) noexcept
      : d_(bridge), t_(t), retries_(bridge) {
    if (const auto p = read_pcie(d_); p && p->downstream()) {
      pcie_ = true;
      if (const auto l = read_link(d_)) {
        reporting_ = l->active_reporting;
        had_link_ = l->active;
      }
    }
    control_ = d_.read16(reg::bridge_control);
    d_.write16(reg::bridge_control,
               static_cast<std::uint16_t>(control_ | bridge_ctl::secondary_reset));
    at_ = now_us + t_.assert_us;
  }

  [[nodiscard]] reset_state state() const noexcept { return state_; }
  [[nodiscard]] bool finished() const noexcept { return state_ >= reset_state::done; }

  // Advances the reset at `now_us`; returns when to call again, or nothing once finished.
  std::optional<std::uint64_t> poll(std::uint64_t now_us) noexcept {
    switch (state_) {
    case reset_state::asserting:
      if (now_us < at_)
        return at_;
      d_.write16(reg::bridge_control,
                 static_cast<std::uint16_t>(control_ & ~bridge_ctl::secondary_reset));
      if (pcie_ && reporting_ && had_link_) {
        state_ = reset_state::link;
        start_ = now_us;
        return now_us;
      }
      return settle(now_us);
    case reset_state::link:
      if (const auto l = read_link(d_); l && l->active)
        return settle(now_us);
      if (now_us - start_ >= t_.link_us)
        return finish(reset_state::link_down);
      return now_us + t_.poll_us;
    case reset_state::settling:
      if (now_us < at_)
        return at_;
      if (!pcie_)
        return finish(reset_state::done);
      if (reporting_ && !had_link_)
        if (const auto l = read_link(d_); !l || !l->active)
          return finish(reset_state::no_device);
      state_ = reset_state::ready;
      start_ = now_us;
      [[fallthrough]];
    case reset_state::ready: {
      const std::uint8_t sec = d_.read8(reg::secondary_bus);
      if (!absent(device<C>(d_.config(), {sec, 0, 0}).vendor()))
        return finish(reset_state::done);
      if (now_us - start_ >= t_.ready_us)
        return finish(reset_state::timed_out);
      return now_us + t_.poll_us;
    }
    default:
      return std::nullopt;
    }
  }

private:
  std::optional<std::uint64_t> settle(std::uint64_t now_us) noexcept {
    state_ = reset_state::settling;
    // A port faster than 5 GT/s counts its 100 ms from the link coming up (the link
    // state above); one that cannot report it waits as a slow one does (6.6.1).
    at_ = now_us + (pcie_ ? t_.settle_us : t_.conventional_settle_us);
    return at_;
  }
  std::optional<std::uint64_t> finish(reset_state s) noexcept {
    state_ = s;
    retries_.put_back();
    return std::nullopt;
  }

  device<C> d_;
  reset_timing t_;
  retry_visibility<C> retries_;
  reset_state state_ = reset_state::asserting;
  std::uint64_t at_ = 0, start_ = 0;
  std::uint16_t control_ = 0;
  bool pcie_ = false; // the bridge is a downstream port
  bool reporting_ = false, had_link_ = false;
};

// The blocking form, for boot: `now()` returns microseconds of a monotonic clock and
// `sleep(us)` waits about that long. Returns the final state. It blocks the core for at
// least the settle time (100 ms; 1 s behind a conventional bridge), so a cooperative
// caller at run time drives secondary_reset from its timer instead.
template <config_access C, class Now, class Sleep>
reset_state reset_secondary_bus(device<C> bridge, Now&& now, Sleep&& sleep,
                                reset_timing t = {}) noexcept {
  secondary_reset<C> r(bridge, now(), t);
  while (const auto next = r.poll(now())) {
    const std::uint64_t n = now();
    sleep(*next > n ? *next - n : std::uint64_t{0});
  }
  return r.state();
}

} // namespace vtr::pci

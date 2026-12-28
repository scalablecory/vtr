// Simulated USB for the class-driver and controller tests (hosted: it allocates):
//  - `function`: a device as the bus sees it, one packet at a time; `standard_function`
//    answers the standard requests from its descriptors;
//  - `ecm_model`: a CDC-ECM network function written from the CDC ECM 1.2 specification,
//    shaped like QEMU's usb-net (a vendor configuration first, the ECM one second; a
//    notification endpoint; 64-byte bulk packets), with switches for the faults a device
//    can have (halted endpoints that STALL until CLEAR_FEATURE(ENDPOINT_HALT) among them);
//  - `hub_model`: a full-speed hub (USB 2.0 ch. 11) with functions plugged into its
//    ports, port power, reset and change bits, the status-change endpoint, over-current,
//    and switches for a reset that never ends, a hub descriptor that stalls, and a
//    status-change endpoint that stalls, fails or reports nonsense;
//  - `sim_host`: a host controller (host.hpp) with one root port, moving one packet per
//    running transfer per poll, with switches for controller faults and a check of the
//    non-coherent DMA rule for IN buffers (`check_dma_lines`).
// hal/dwc2's register model drives the same functions, so one set of device models
// serves every controller.
//
// The member functions' bodies are in detail/sim_host_impl.hpp, included at the end.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <optional>
#include <span>
#include <vector>
#include <vtr/io/address.hpp>
#include <vtr/usb/cdc_ecm.hpp>
#include <vtr/usb/controller.hpp>
#include <vtr/usb/host.hpp>
#include <vtr/usb/hub.hpp>
#include <vtr/usb/usb.hpp>

namespace vtr::usb::testing {

using cdc::class_communications;
using cdc::class_data;
using cdc::notify_network_connection;
using cdc::request_set_ethernet_packet_filter;
using cdc::subclass_ethernet;
using cdc::subtype_ethernet;
using cdc::subtype_header;
using cdc::subtype_union;

using bytes = std::vector<std::byte>;
enum class reply : std::uint8_t { ack, nak, stall, error };

inline void put16(bytes& b, std::uint16_t v) {
  b.push_back(static_cast<std::byte>(v & 0xff));
  b.push_back(static_cast<std::byte>(v >> 8));
}
inline void put(bytes& b, std::initializer_list<unsigned> v) {
  for (unsigned x : v)
    b.push_back(static_cast<std::byte>(x));
}

class function {
public:
  virtual ~function() = default;
  usb::speed speed = usb::speed::full;
  std::uint8_t address = 0;
  std::uint16_t max_packet0 = 64;
  // A control transfer: `s`, then (OUT) the data stage's bytes in `out`, or (IN) the
  // bytes the function answers with appended to `in` (the controller sends at most
  // s.length of them). nak: it does not answer, and is asked again.
  virtual reply control(const setup_packet& s, std::span<const std::byte> out, bytes& in) = 0;
  // Called after a control transfer's status stage (SET_ADDRESS takes effect then).
  virtual void after_status() {}
  // One IN packet from endpoint `ep` of at most `max` bytes into `data` (cleared first).
  virtual reply in(std::uint8_t ep, std::size_t max, bytes& data) = 0;
  // One OUT packet to endpoint `ep`.
  virtual reply out(std::uint8_t ep, std::span<const std::byte> packet) = 0;
  virtual void bus_reset() { address = 0; }
  // The function at `addr` at or below this one (a hub answers for its children).
  virtual function* find(std::uint8_t addr) { return addr == address ? this : nullptr; }
};

// Standard requests from descriptors; class requests go to class_request().
class standard_function : public function {
public:
  bytes device_descriptor;
  std::vector<bytes> configurations;
  std::map<std::uint8_t, bytes> strings; // index -> descriptor (0: the languages)
  std::uint8_t configuration = 0;
  std::map<std::uint8_t, std::uint8_t> alternates; // interface -> setting
  unsigned requests = 0, stalls = 0;
  bool stall_everything = false;
  std::optional<std::uint8_t> stall_descriptor_type; // GET_DESCRIPTOR of this type stalls

  static bytes string_descriptor(std::string_view s);

  reply control(const setup_packet& s, std::span<const std::byte> out, bytes& in) override;
  void after_status() override;
  void bus_reset() override;

protected:
  virtual reply class_request(const setup_packet&, std::span<const std::byte>, bytes&) {
    return reply::stall;
  }
  virtual bool on_set_interface(std::uint8_t, std::uint8_t) { return false; }
  virtual void on_configured() {}
  // CLEAR_FEATURE(ENDPOINT_HALT) for endpoint address `ep` (9.4.5).
  virtual void on_clear_halt(std::uint8_t) {}
  reply stalled() {
    ++stalls;
    return reply::stall;
  }

private:
  std::optional<std::uint8_t> pending_address_;
};

// A CDC-ECM function. Configuration 1 (index 0) is vendor-specific; configuration 2
// (index 1) is ECM: interface 0 communications (Ethernet subclass) with header, union and
// Ethernet descriptors and interrupt IN endpoint 1; interface 1 data, alternate 0 without
// endpoints and alternate 1 with bulk IN 2 and bulk OUT 2.
struct ecm_options {
  io::mac_address mac{{0x02, 0x76, 0x74, 0x72, 0x00, 0x02}};
  std::uint16_t max_segment = 1514;
  std::uint16_t bulk_packet = 64;
  bool notify_endpoint = true;
  bool refuse_filter = false;
  const char* mac_string = nullptr; // replaces the MAC's hex digits
};

class ecm_model : public standard_function {
public:
  using options = ecm_options;
  explicit ecm_model(options o = options()) : o_(o) { build(); }

  options o_;
  std::deque<bytes> to_host;     // frames the function will send (each ends short or ZLP)
  std::deque<bytes> raw_to_host; // packets sent as they are (no framing), before frames
  std::vector<bytes> from_host;  // frames the host sent
  std::deque<bytes> notifications;
  std::uint16_t filter = 0;
  unsigned filter_requests = 0, bulk_in_naks = 0, zero_length_out = 0;
  bool stall_bulk_in = false, error_bulk_out = false;
  bool nak_bulk_out = false; // review P13BU-12: the function never takes OUT data
  unsigned bulk_out_naks = 0;
  // Halted endpoints (9.4.5): STALL until the host clears the halt.
  bool halted_in = false, halted_out = false, halted_notify = false;
  unsigned halts_cleared = 0;

  bool data_on() const {
    auto it = alternates.find(1);
    return configuration == 2 && it != alternates.end() && it->second == 1;
  }
  void notify_connection(bool up);

  reply in(std::uint8_t ep, std::size_t max, bytes& data) override;
  reply out(std::uint8_t ep, std::span<const std::byte> packet) override;
  // A bus reset ends the frames in progress both ways (the device starts over).
  void bus_reset() override;

protected:
  reply class_request(const setup_packet& s, std::span<const std::byte>, bytes&) override;
  bool on_set_interface(std::uint8_t iface, std::uint8_t alt) override;
  void on_clear_halt(std::uint8_t ep) override;

private:
  void build();
  static void fix_total(bytes& c) {
    c[2] = static_cast<std::byte>(c.size() & 0xff);
    c[3] = static_cast<std::byte>(c.size() >> 8);
  }
  std::size_t in_at_ = 0;
  bool zlp_due_ = false;
  bytes out_frame_;
};

// A full-speed hub (USB 2.0 chapter 11, shaped like QEMU's usb-hub) with functions on its
// ports. A port passes traffic to its function only while it is enabled (after a port
// reset); a reset completes after `reset_polls` GET_PORT_STATUS requests (never with
// `reset_sticks`; with the port left disabled with `reset_disables`).
class hub_model : public standard_function {
public:
  explicit hub_model(std::uint8_t ports = 4);

  struct port {
    function* child = nullptr;
    bool powered = false, enabled = false, resetting = false, over_current = false;
    bool c_connection = false, c_enable = false, c_over_current = false, c_reset = false;
    int polls_left = 0;
    unsigned failing_reads = 0; // GET_PORT_STATUS stalls this often
    [[nodiscard]] bool changed() const {
      return c_connection || c_enable || c_over_current || c_reset;
    }
  };
  std::array<port, hub_max_ports + 1> port_{}; // 1-based
  int reset_polls = 1;
  bool reset_sticks = false;
  bool reset_disables = false; // a reset ends with the port connected but not enabled
  bool stall_hub_descriptor = false;
  unsigned resets = 0, status_reads = 0, disables = 0;
  // The status-change endpoint (1): NAK while nothing changed.
  bool halted_changes = false;        // STALL until CLEAR_FEATURE(ENDPOINT_HALT)
  bool stall_changes = false;         // STALL always
  bool error_changes = false;         // a transaction error always
  std::optional<bytes> forced_report; // sent in place of the bitmap, at every read
  unsigned reports = 0, change_naks = 0, halts_cleared = 0, hub_status_reads = 0;
  // The hub's own state (wHubStatus and wHubChange as they are on the bus).
  std::uint16_t hub_status = 0, hub_change = 0;
  // CLEAR_TT_BUFFER, which a high-speed hub takes: the buffers named (wValue), or a STALL.
  std::vector<std::uint16_t> tt_clears;
  bool stall_tt_clears = false;

  void plug(std::uint8_t p, function* f);
  void unplug(std::uint8_t p);
  // The hub disables a port after an error on it (11.8.1).
  void port_error(std::uint8_t number) {
    port_[number].enabled = false;
    port_[number].c_enable = true;
  }
  // An over-current condition on a port begins (its power goes) or ends.
  void set_over_current(std::uint8_t number, bool on);

  reply in(std::uint8_t ep, std::size_t max, bytes& data) override;
  reply out(std::uint8_t, std::span<const std::byte>) override { return reply::stall; }
  void bus_reset() override;
  function* find(std::uint8_t addr) override;

protected:
  void on_clear_halt(std::uint8_t ep) override {
    if (ep == 0x81) {
      halted_changes = false;
      ++halts_cleared;
    }
  }
  reply class_request(const setup_packet& s, std::span<const std::byte>, bytes& in) override;

private:
  std::uint8_t ports_;
};

// A host controller over simulated functions: one root port, `channels` transfers at
// once, one packet per running transfer per poll. It keeps the devices' data toggles (DATA0
// after SET_CONFIGURATION, after SET_INTERFACE for every endpoint of the device, and
// after CLEAR_FEATURE(ENDPOINT_HALT)) and loses a packet whose toggle disagrees, as a bus
// does. NAKs on bulk and control endpoints are
// retried at the next poll (and are not progress); a NAK on an interrupt endpoint ends
// the transfer with timed_out.
class sim_host {
public:
  explicit sim_host(unsigned channels = 4) : channels_(channels) {}
  sim_host(const sim_host&) = delete;
  ~sim_host() { shutdown(); }

  // --- faults ------------------------------------------------------------------------------
  bool hang = false;      // running transfers make no progress (cancel still works)
  bool holds_on = false;  // a running transfer goes on when canceled (a channel that won't halt)
  unsigned fail_next = 0; // the next N transfers to start fail with `fail_with`
  io::error fail_with = io::error::io_failure;
  bool fail_in_doubt = false; // and leave the pipe `in_doubt`, until a packet comes
  // A non-coherent controller's rule: the storage of every IN buffer (what the device
  // writes, and what unmap invalidates) is whole 64-byte lines of its own. Counted when on.
  bool check_dma_lines = false;
  std::uint64_t dma_line_faults = 0;
  std::uint64_t started = 0, packets = 0, naks = 0, max_running = 0;
  std::vector<transfer*> start_order; // every transfer as it started
  // Bulk and interrupt packets lost because the pipe's toggle and the device's disagreed.
  std::uint64_t toggle_mismatches = 0;

  void attach(function* f) {
    f_ = f;
    enabled_ = false;
  }
  void detach() {
    f_ = nullptr;
    enabled_ = false;
  }
  port_status port() const noexcept {
    return {f_ != nullptr, enabled_, false, f_ ? f_->speed : usb::speed::full};
  }
  void set_port_reset(bool on);
  // It never stops by itself, and takes transfers after a shutdown() too.
  [[nodiscard]] static bool ready() noexcept { return true; }

  void submit(transfer& t) noexcept { q_.submit(t); }
  bool poll() noexcept;
  // Every transfer fails with closed (running ones too).
  void shutdown() noexcept;
  [[nodiscard]] unsigned running() const noexcept;

private:
  struct chan {
    transfer* t = nullptr;
    bytes in{};
    std::size_t at = 0; // bytes moved in the data stage
    bool zlp_sent = false;
  };
  function* target(const transfer& t);
  void begin(chan& c);
  bool step(chan& c);
  void finish(chan& c, io::result<std::size_t> r);
  bool& device_toggle(function* f, unsigned endpoint_address) {
    return device_toggles_[{f, endpoint_address}];
  }
  // What a request resets on the device (9.1.1.5, 9.4.5).
  void reset_toggles(function* f, const setup_packet& s);

  // The device's side of each endpoint's data toggle, DATA0 when absent.
  std::map<std::pair<function*, unsigned>, bool> device_toggles_;
  unsigned channels_;
  std::array<chan, 16> run_{};
  transfer_queue q_;
  function* f_ = nullptr;
  bool enabled_ = false, resetting_ = false;
};
static_assert(host_controller<sim_host>);
static_assert(root_hub<sim_host>);

} // namespace vtr::usb::testing

#include <vtr/usb/testing/detail/sim_host_impl.hpp> // IWYU pragma: export

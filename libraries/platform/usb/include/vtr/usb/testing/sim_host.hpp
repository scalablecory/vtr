// Simulated USB for the class-driver and controller tests (hosted: it allocates):
//  - `function`: a device as the bus sees it, one packet at a time; `standard_function`
//    answers the standard requests from its descriptors;
//  - `ecm_model`: a CDC-ECM network function written from the CDC ECM 1.2 specification,
//    shaped like QEMU's usb-net (a vendor configuration first, the ECM one second; a
//    notification endpoint; 64-byte bulk packets), with switches for the faults a device
//    can have (halted endpoints that STALL until CLEAR_FEATURE(ENDPOINT_HALT) among them);
//  - `hub_model`: a full-speed hub (USB 2.0 ch. 11) with functions plugged into its
//    ports, port power, reset and change bits, and switches for a reset that never ends
//    and a hub descriptor that stalls;
//  - `sim_host`: a host controller (host.hpp) with one root port, moving one packet per
//    running transfer per poll, with switches for controller faults and a check of the
//    non-coherent DMA rule for IN buffers (`check_dma_lines`).
// hal/dwc2's register model drives the same functions, so one set of device models
// serves every controller.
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
  // s.length of them). ack or stall.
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

  static bytes string_descriptor(std::string_view s) {
    bytes b;
    b.push_back(static_cast<std::byte>(2 + 2 * s.size()));
    b.push_back(static_cast<std::byte>(descriptor::string));
    for (char c : s)
      put16(b, static_cast<std::uint8_t>(c));
    return b;
  }

  reply control(const setup_packet& s, std::span<const std::byte> out, bytes& in) override {
    ++requests;
    if (stall_everything)
      return stalled();
    if ((s.request_type & 0x60) != request_type::standard)
      return class_request(s, out, in) == reply::ack ? reply::ack : stalled();
    switch (s.request) {
    case request::get_descriptor: {
      const std::uint8_t type = static_cast<std::uint8_t>(s.value >> 8);
      const std::uint8_t index = static_cast<std::uint8_t>(s.value);
      if (stall_descriptor_type && *stall_descriptor_type == type)
        return stalled();
      const bytes* d = nullptr;
      if (type == descriptor::device)
        d = &device_descriptor;
      else if (type == descriptor::configuration && index < configurations.size())
        d = &configurations[index];
      else if (type == descriptor::string && strings.contains(index))
        d = &strings[index];
      if (d == nullptr)
        return stalled();
      in.insert(in.end(), d->begin(), d->end());
      return reply::ack;
    }
    case request::set_address:
      if (s.value > max_address)
        return stalled();
      pending_address_ = static_cast<std::uint8_t>(s.value);
      return reply::ack;
    case request::set_configuration: {
      const auto v = static_cast<std::uint8_t>(s.value);
      bool ok = v == 0;
      for (const auto& c : configurations)
        ok |= c.size() > 5 && std::to_integer<std::uint8_t>(c[5]) == v;
      if (!ok)
        return stalled();
      configuration = v;
      alternates.clear();
      on_configured();
      return reply::ack;
    }
    case request::get_configuration:
      in.push_back(std::byte{configuration});
      return reply::ack;
    case request::set_interface:
      if (configuration == 0 ||
          !on_set_interface(static_cast<std::uint8_t>(s.index), static_cast<std::uint8_t>(s.value)))
        return stalled();
      alternates[static_cast<std::uint8_t>(s.index)] = static_cast<std::uint8_t>(s.value);
      return reply::ack;
    case request::clear_feature:
      if (s.request_type == request_type::to_endpoint && s.value == feature_endpoint_halt)
        on_clear_halt(static_cast<std::uint8_t>(s.index));
      return reply::ack;
    default:
      return stalled();
    }
  }
  void after_status() override {
    if (pending_address_) {
      address = *pending_address_;
      pending_address_.reset();
    }
  }
  void bus_reset() override {
    function::bus_reset();
    configuration = 0;
    alternates.clear();
    pending_address_.reset();
  }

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
  void notify_connection(bool up) {
    bytes n;
    put(n, {0xa1, notify_network_connection, up ? 1u : 0u, 0, 0, 0, 0, 0});
    notifications.push_back(n);
  }

  reply in(std::uint8_t ep, std::size_t max, bytes& data) override {
    data.clear();
    if (ep == 1 && configuration == 2 && o_.notify_endpoint) {
      if (halted_notify)
        return reply::stall;
      if (notifications.empty())
        return reply::nak;
      auto n = notifications.front();
      notifications.pop_front();
      data.assign(n.begin(), n.begin() + static_cast<std::ptrdiff_t>(std::min(max, n.size())));
      return reply::ack;
    }
    if (ep != 2 || !data_on())
      return reply::stall;
    if (stall_bulk_in || halted_in)
      return reply::stall;
    if (!raw_to_host.empty()) {
      data = raw_to_host.front();
      raw_to_host.pop_front();
      return reply::ack;
    }
    if (to_host.empty()) {
      ++bulk_in_naks;
      return reply::nak;
    }
    const bytes& f = to_host.front();
    const std::size_t n = std::min<std::size_t>({max, o_.bulk_packet, f.size() - in_at_});
    data.assign(f.begin() + static_cast<std::ptrdiff_t>(in_at_),
                f.begin() + static_cast<std::ptrdiff_t>(in_at_ + n));
    in_at_ += n;
    // A frame ends with a short packet; one whose length is a multiple of the packet
    // size ends with a zero-length one after its last full packet.
    if (in_at_ == f.size() && (n < o_.bulk_packet || zlp_due_)) {
      to_host.pop_front();
      in_at_ = 0;
      zlp_due_ = false;
    } else if (in_at_ == f.size()) {
      zlp_due_ = true;
    }
    return reply::ack;
  }
  reply out(std::uint8_t ep, std::span<const std::byte> packet) override {
    if (ep != 2 || !data_on() || halted_out)
      return reply::stall;
    if (error_bulk_out)
      return reply::error;
    if (nak_bulk_out) {
      ++bulk_out_naks;
      return reply::nak;
    }
    if (packet.size() > o_.bulk_packet)
      return reply::error;
    out_frame_.insert(out_frame_.end(), packet.begin(), packet.end());
    if (packet.size() < o_.bulk_packet) {
      if (packet.empty())
        ++zero_length_out;
      if (!out_frame_.empty() || packet.empty())
        from_host.push_back(out_frame_);
      out_frame_.clear();
    }
    return reply::ack;
  }
  // A bus reset ends the frames in progress both ways (the device starts over).
  void bus_reset() override {
    standard_function::bus_reset();
    in_at_ = 0;
    zlp_due_ = false;
    out_frame_.clear();
  }

protected:
  reply class_request(const setup_packet& s, std::span<const std::byte>, bytes&) override {
    if (s.request == request_set_ethernet_packet_filter &&
        s.request_type == (request_type::class_ | request_type::to_interface) && s.index == 0 &&
        configuration == 2) {
      ++filter_requests;
      if (o_.refuse_filter)
        return reply::stall;
      filter = s.value;
      return reply::ack;
    }
    return reply::stall;
  }
  bool on_set_interface(std::uint8_t iface, std::uint8_t alt) override {
    if (configuration != 2)
      return false;
    return (iface == 0 && alt == 0) || (iface == 1 && alt <= 1);
  }
  void on_clear_halt(std::uint8_t ep) override {
    ++halts_cleared;
    if (ep == 0x82)
      halted_in = false;
    else if (ep == 0x02)
      halted_out = false;
    else if (ep == 0x81)
      halted_notify = false;
  }

private:
  void build() {
    device_descriptor.clear();
    put(device_descriptor, {18, descriptor::device, 0x00, 0x02, class_communications, 0, 0,
                            max_packet0, 0x25, 0x05, 0xa2, 0xa4, 0, 0, 1, 2, 3, 2});
    bytes vendor;
    put(vendor, {9, descriptor::configuration, 0, 0, 1, 1, 0, 0xc0, 0x32});
    put(vendor, {9, descriptor::interface, 0, 0, 2, 0xff, 0, 0, 0});
    put(vendor, {7, descriptor::endpoint, 0x81, 2, 64, 0, 0});
    put(vendor, {7, descriptor::endpoint, 0x01, 2, 64, 0, 0});
    fix_total(vendor);
    bytes ecm;
    put(ecm, {9, descriptor::configuration, 0, 0, 2, 2, 0, 0xc0, 0x32});
    put(ecm, {9, descriptor::interface, 0, 0, o_.notify_endpoint ? 1u : 0u, class_communications,
              subclass_ethernet, 0, 0});
    put(ecm, {5, descriptor::cs_interface, subtype_header, 0x10, 0x01});
    put(ecm, {5, descriptor::cs_interface, subtype_union, 0, 1});
    put(ecm, {13, descriptor::cs_interface, subtype_ethernet, 4, 0, 0, 0, 0,
              static_cast<unsigned>(o_.max_segment & 0xff),
              static_cast<unsigned>(o_.max_segment >> 8), 0, 0, 0});
    if (o_.notify_endpoint)
      put(ecm, {7, descriptor::endpoint, 0x81, 3, 16, 0, 5});
    put(ecm, {9, descriptor::interface, 1, 0, 0, class_data, 0, 0, 0});
    put(ecm, {9, descriptor::interface, 1, 1, 2, class_data, 0, 0, 0});
    put(ecm, {7, descriptor::endpoint, 0x82, 2, static_cast<unsigned>(o_.bulk_packet & 0xff),
              static_cast<unsigned>(o_.bulk_packet >> 8), 0});
    put(ecm, {7, descriptor::endpoint, 0x02, 2, static_cast<unsigned>(o_.bulk_packet & 0xff),
              static_cast<unsigned>(o_.bulk_packet >> 8), 0});
    fix_total(ecm);
    configurations = {vendor, ecm};
    bytes langs;
    put(langs, {4, descriptor::string, 0x09, 0x04});
    strings[0] = langs;
    strings[1] = string_descriptor("vtr");
    strings[2] = string_descriptor("simulated ECM");
    strings[3] = string_descriptor("0001");
    char hex[13] = {};
    static constexpr char digits[] = "0123456789ABCDEF";
    for (int i = 0; i < 6; ++i) {
      hex[2 * i] = digits[o_.mac.bytes[i] >> 4];
      hex[2 * i + 1] = digits[o_.mac.bytes[i] & 15];
    }
    strings[4] = string_descriptor(o_.mac_string ? o_.mac_string : hex);
  }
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
  explicit hub_model(std::uint8_t ports = 4) : ports_(ports) {
    put(device_descriptor, {18, descriptor::device, 0x00, 0x02, class_hub, 0, 0, max_packet0, 0x09,
                            0x04, 0xaa, 0x55, 0x01, 0x01, 0, 0, 0, 1});
    bytes c;
    put(c, {9, descriptor::configuration, 25, 0, 1, 1, 0, 0xe0, 0});
    put(c, {9, descriptor::interface, 0, 0, 1, class_hub, 0, 0, 0});
    put(c, {7, descriptor::endpoint, 0x81, 3, 2, 0, 0xff});
    configurations = {c};
    strings[0] =
        bytes{std::byte{4}, std::byte{descriptor::string}, std::byte{0x09}, std::byte{0x04}};
  }

  struct port {
    function* child = nullptr;
    bool powered = false, enabled = false, resetting = false;
    bool c_connection = false, c_reset = false;
    int polls_left = 0;
  };
  std::array<port, hub_max_ports + 1> port_{}; // 1-based
  int reset_polls = 1;
  bool reset_sticks = false;
  bool reset_disables = false; // a reset ends with the port connected but not enabled
  bool stall_hub_descriptor = false;
  unsigned resets = 0, status_reads = 0;

  void plug(std::uint8_t p, function* f) {
    port_[p].child = f;
    port_[p].c_connection = true;
    port_[p].enabled = false;
  }
  void unplug(std::uint8_t p) {
    port_[p].child = nullptr;
    port_[p].enabled = false;
    port_[p].c_connection = true;
  }

  reply in(std::uint8_t, std::size_t, bytes& data) override {
    data.clear();
    return reply::nak; // no status-change reports: the driver polls the ports
  }
  reply out(std::uint8_t, std::span<const std::byte>) override { return reply::stall; }
  void bus_reset() override {
    standard_function::bus_reset();
    for (auto& p : port_) {
      p.powered = p.enabled = p.resetting = false;
      if (p.child)
        p.child->bus_reset();
    }
  }
  function* find(std::uint8_t addr) override {
    if (addr == address)
      return this;
    for (std::uint8_t i = 1; i <= ports_; ++i)
      if (port_[i].child && port_[i].enabled && port_[i].powered)
        if (function* f = port_[i].child->find(addr))
          return f;
    return nullptr;
  }

protected:
  reply class_request(const setup_packet& s, std::span<const std::byte>, bytes& in) override {
    const bool to_port = (s.request_type & 0x1f) == request_type::to_other;
    if (s.request == request::get_descriptor && s.value >> 8 == descriptor::hub) {
      if (stall_hub_descriptor)
        return reply::stall;
      const std::uint8_t len = static_cast<std::uint8_t>(7 + 2 * ((ports_ + 8) / 8));
      put(in, {len, descriptor::hub, ports_, 0x09, 0x00, 10, 0});
      for (int i = 0; i < 2 * ((ports_ + 8) / 8); ++i)
        in.push_back(i < (ports_ + 8) / 8 ? std::byte{0x00} : std::byte{0xff});
      return reply::ack;
    }
    if (!to_port || s.index == 0 || s.index > ports_ || configuration == 0)
      return reply::stall;
    port& p = port_[s.index];
    switch (s.request) {
    case request::get_status: {
      ++status_reads;
      if (p.resetting && !reset_sticks && --p.polls_left <= 0) {
        p.resetting = false;
        p.enabled = p.child != nullptr && !reset_disables;
        p.c_reset = true;
      }
      std::uint16_t st = 0, ch = 0;
      if (p.child)
        st |= 1u << 0;
      if (p.enabled)
        st |= 1u << 1;
      if (p.resetting)
        st |= 1u << 4;
      if (p.powered)
        st |= 1u << 8;
      if (p.child && p.child->speed == usb::speed::low)
        st |= 1u << 9;
      if (p.child && p.child->speed == usb::speed::high)
        st |= 1u << 10;
      if (p.c_connection)
        ch |= 1u << 0;
      if (p.c_reset)
        ch |= 1u << 4;
      put16(in, st);
      put16(in, ch);
      return reply::ack;
    }
    case request::set_feature:
      if (s.value == hub_feature::port_power) {
        p.powered = true;
        return reply::ack;
      }
      if (s.value == hub_feature::port_reset && p.powered) {
        ++resets;
        p.resetting = true;
        p.enabled = false;
        p.polls_left = reset_polls;
        if (p.child)
          p.child->bus_reset();
        return reply::ack;
      }
      return reply::stall;
    case request::clear_feature:
      if (s.value == hub_feature::c_port_connection)
        p.c_connection = false;
      else if (s.value == hub_feature::c_port_reset)
        p.c_reset = false;
      else if (s.value == hub_feature::port_enable)
        p.enabled = false;
      else
        return reply::stall;
      return reply::ack;
    default:
      return reply::stall;
    }
  }

private:
  std::uint8_t ports_;
};

// A host controller over simulated functions: one root port, `channels` transfers at
// once, one packet per running transfer per poll. NAKs on bulk and control endpoints are
// retried at the next poll (and are not progress); a NAK on an interrupt endpoint ends
// the transfer with timed_out.
class sim_host {
public:
  explicit sim_host(unsigned channels = 4) : channels_(channels) {}
  sim_host(const sim_host&) = delete;
  ~sim_host() { shutdown(); }

  // --- faults ------------------------------------------------------------------------------
  bool hang = false;      // running transfers make no progress (cancel still works)
  unsigned fail_next = 0; // the next N transfers to start fail with `fail_with`
  io::error fail_with = io::error::io_failure;
  // A non-coherent controller's rule: the storage of every IN buffer (what the device
  // writes, and what unmap invalidates) is whole 64-byte lines of its own. Counted when on.
  bool check_dma_lines = false;
  std::uint64_t dma_line_faults = 0;
  std::uint64_t started = 0, packets = 0, naks = 0, max_running = 0;
  std::vector<transfer*> start_order; // every transfer as it started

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
  void set_port_reset(bool on) {
    if (on) {
      enabled_ = false;
      resetting_ = true;
    } else if (resetting_) {
      resetting_ = false;
      if (f_ != nullptr) {
        f_->bus_reset();
        enabled_ = true;
      }
    }
  }

  void submit(transfer& t) noexcept { q_.submit(t); }
  bool poll() noexcept {
    bool progress = false;
    for (auto& c : run_) {
      if (c.t == nullptr)
        continue;
      if (c.t->cancel_requested) {
        finish(c, std::unexpected(io::error::canceled));
        progress = true;
        continue;
      }
      if (!hang)
        progress |= step(c);
    }
    for (std::size_t i = 0; i < channels_ && i < run_.size(); ++i) {
      if (run_[i].t != nullptr)
        continue;
      transfer* t = q_.next();
      if (t == nullptr)
        break;
      run_[i] = chan{t};
      ++started;
      start_order.push_back(t);
      std::uint64_t n = 0;
      for (auto& c : run_)
        n += c.t != nullptr;
      max_running = std::max(max_running, n);
      progress = true;
      if (fail_next > 0) {
        --fail_next;
        finish(run_[i], std::unexpected(fail_with));
      } else {
        begin(run_[i]);
      }
    }
    progress |= q_.reap_canceled();
    progress |= q_.deliver();
    return progress;
  }
  // Every transfer fails with closed (running ones too).
  void shutdown() noexcept {
    for (auto& c : run_)
      if (c.t != nullptr)
        finish(c, std::unexpected(io::error::closed));
    q_.fail_pending(io::error::closed);
    q_.deliver();
  }
  [[nodiscard]] unsigned running() const noexcept {
    unsigned n = 0;
    for (const auto& c : run_)
      n += c.t != nullptr;
    return n;
  }

private:
  struct chan {
    transfer* t = nullptr;
    bytes in{};
    std::size_t at = 0; // bytes moved in the data stage
    bool zlp_sent = false;
  };
  function* target(const transfer& t) {
    if (!enabled_ || f_ == nullptr)
      return nullptr;
    return f_->find(t.p->address);
  }
  void begin(chan& c) {
    transfer& t = *c.t;
    const pipe& p = *t.p;
    const bool in = p.type == transfer_type::control ? t.setup.in() : p.dir == direction::in;
    if (check_dma_lines && in &&
        (reinterpret_cast<std::uintptr_t>(t.buffer.storage()) % 64 != 0 ||
         t.buffer.capacity() % 64 != 0))
      ++dma_line_faults;
    if (p.type == transfer_type::control) {
      if (t.setup.in() ? t.buffer.tailroom() < control_in_room(p, t.setup.length)
                       : t.buffer.size() != t.setup.length)
        finish(c, std::unexpected(io::error::invalid_argument));
      return;
    }
    if (p.dir == direction::in) {
      t.requested = in_request_size(p, t.buffer.empty() ? 0 : t.buffer.tailroom());
      if (t.requested == 0)
        finish(c, std::unexpected(io::error::invalid_argument));
    } else {
      t.requested = t.buffer.size();
    }
  }
  bool step(chan& c) {
    transfer& t = *c.t;
    pipe& p = *t.p;
    function* f = target(t);
    if (f == nullptr) {
      finish(c, std::unexpected(io::error::not_connected));
      return true;
    }
    ++packets;
    if (p.type == transfer_type::control) {
      if (t.stage == 0) { // SETUP and the data stage
        c.in.clear();
        const auto out = t.setup.in() ? std::span<const std::byte>() : t.buffer.bytes();
        if (f->control(t.setup, out, c.in) != reply::ack) {
          finish(c, std::unexpected(io::error::unsupported));
          return true;
        }
        t.stage = 1;
        return true;
      }
      std::size_t n = 0;
      if (t.setup.in()) {
        n = std::min<std::size_t>(c.in.size(), t.setup.length);
        if (n > 0)
          std::memcpy(t.buffer.append(static_cast<std::uint32_t>(n)).data(), c.in.data(), n);
      } else {
        n = t.setup.length;
      }
      f->after_status();
      finish(c, n);
      return true;
    }
    if (p.dir == direction::in) {
      bytes pkt;
      const reply r = f->in(p.endpoint, p.max_packet, pkt);
      if (r == reply::nak) {
        ++naks;
        if (p.type == transfer_type::interrupt) {
          finish(c, std::unexpected(io::error::timed_out));
          return true;
        }
        return false;
      }
      if (r != reply::ack) {
        finish(c,
               std::unexpected(r == reply::stall ? io::error::unsupported : io::error::io_failure));
        return true;
      }
      if (pkt.size() > p.max_packet || pkt.size() > t.requested - c.at) {
        finish(c, std::unexpected(io::error::message_too_long));
        return true;
      }
      if (!pkt.empty()) // a zero-length packet: nothing to copy, and its data() may be null
        std::memcpy(t.buffer.append(static_cast<std::uint32_t>(pkt.size())).data(), pkt.data(),
                    pkt.size());
      c.at += pkt.size();
      p.toggle = !p.toggle;
      if (pkt.size() < p.max_packet || c.at == t.requested)
        finish(c, c.at);
      return true;
    }
    // OUT: the next packet (an empty transfer is one zero-length packet).
    const std::size_t n = std::min<std::size_t>(p.max_packet, t.buffer.size() - c.at);
    const reply r = f->out(p.endpoint, t.buffer.bytes().subspan(c.at, n));
    if (r == reply::nak) {
      ++naks;
      return false;
    }
    if (r != reply::ack) {
      finish(c,
             std::unexpected(r == reply::stall ? io::error::unsupported : io::error::io_failure));
      return true;
    }
    c.at += n;
    p.toggle = !p.toggle;
    if (c.at == t.buffer.size())
      finish(c, c.at);
    return true;
  }
  void finish(chan& c, io::result<std::size_t> r) {
    transfer* t = c.t;
    c = chan{};
    q_.finish(*t, std::move(r));
  }

  unsigned channels_;
  std::array<chan, 16> run_{};
  transfer_queue q_;
  function* f_ = nullptr;
  bool enabled_ = false, resetting_ = false;
};
static_assert(host_controller<sim_host>);
static_assert(root_hub<sim_host>);

} // namespace vtr::usb::testing

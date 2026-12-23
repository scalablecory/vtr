// A simulated time synchronization service, on the simulated VMBus host (vmbus_host.hpp), for
// tests of time_sync.hpp and of images that read the host's time. The sources are in decision
// 0209.
//
// Models: the negotiation of versions once the channel is open, a reading right after it, and
// another every 5 s, as OpenVMM's service does; both formats of a reading.
// Faults: a service that says nothing, or no reading; messages edited before they go.
// What a guest must not do is recorded in the host's `violations`: an answer that is not one,
// or that agrees on a version the service did not name.
#pragma once

#include "vmbus_host.hpp"
#include <cstdint>
#include <cstring>
#include <functional>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/hyperv/time_sync.hpp>

namespace vtr::hyperv::testing {

// The service. Its `device` is what a test offers on the host, which must outlive it.
class time_service {
public:
  time_service(vmbus_host& host, virtual_loop& loop) : host_(&host), loop_(&loop) {
    device.type = vtr::hyperv::time_sync_class;
    device.on_open = [this](vmbus_host&, host_channel& channel) {
      ++opened;
      ++session_;
      if (!silent)
        send(channel, negotiation());
    };
    device.on_close = [this](vmbus_host&, host_channel&) { ++session_; };
    device.on_packet = [this](vmbus_host&, host_channel& channel, const host_packet& packet) {
      hear(channel, packet.payload);
    };
  }
  time_service(const time_service&) = delete;
  time_service& operator=(const time_service&) = delete;

  host_device device;

  // --- how this host does things -------------------------------------------------------
  std::int64_t unix_ns_at_zero = 1'797'000'000'000'000'000;          // its UTC when `loop` said 0
  std::vector<std::uint16_t> frameworks = {1, 3}, kinds = {1, 3, 4}; // major numbers it names
  std::uint8_t reading_flags = 1;                                    // of the first reading
  vtr::time::duration reading_delay = vtr::time::microseconds(50);

  // --- faults --------------------------------------------------------------------------
  bool silent = false;   // says nothing at all
  bool timeless = false; // agrees on a version, and gives no reading
  bool deaf = false;     // reads no answer
  std::function<void(std::vector<std::byte>&)> edit = [](std::vector<std::byte>&) {};

  // --- what a test reads ---------------------------------------------------------------
  int opened = 0, answers = 0;
  std::uint16_t agreed = 0; // the version of the readings; 0: none

  // A message with the two headers before `body`.
  static std::vector<std::byte> message(std::uint16_t type, const std::vector<std::byte>& body) {
    std::vector<std::byte> out(28 + body.size());
    vtr::store_le32(out.data(), 1);
    vtr::store_le32(out.data() + 4, static_cast<std::uint32_t>(20 + body.size()));
    vtr::store_le16(out.data() + 8, 3);
    vtr::store_le16(out.data() + 12, type);
    vtr::store_le16(out.data() + 18, static_cast<std::uint16_t>(body.size()));
    out[25] = std::byte{3}; // a request, to be answered
    std::ranges::copy(body, out.begin() + 28);
    return out;
  }
  [[nodiscard]] std::vector<std::byte> negotiation() const {
    std::vector<std::byte> body(8 + 4 * (frameworks.size() + kinds.size()));
    vtr::store_le16(body.data(), static_cast<std::uint16_t>(frameworks.size()));
    vtr::store_le16(body.data() + 2, static_cast<std::uint16_t>(kinds.size()));
    std::byte* at = body.data() + 8;
    for (const auto* list : {&frameworks, &kinds})
      for (const std::uint16_t major : *list) {
        vtr::store_le16(at, major);
        at += 4;
      }
    return message(0, body);
  }
  [[nodiscard]] static std::vector<std::byte> reading(std::uint16_t version, std::int64_t unix_ns,
                                                      vtr::time::instant at, std::uint8_t flags) {
    std::vector<std::byte> body(version == 4 ? 24 : 28);
    vtr::store_le64(body.data(),
                    static_cast<std::uint64_t>(unix_ns / 100) + 116'444'736'000'000'000u);
    if (version == 4)
      vtr::store_le64(body.data() + 8, static_cast<std::uint64_t>(at.ns / 100));
    body[version == 4 ? 16 : 24] = std::byte{flags};
    return message(4, body);
  }

private:
  void send(host_channel& channel, std::vector<std::byte> bytes) {
    edit(bytes);
    (void)host_->send(channel, 6, 1, ++transaction_, {}, bytes);
  }
  void hear(host_channel& channel, const std::vector<std::byte>& answer) {
    if (deaf)
      return;
    ++answers;
    if (answer.size() < 28 || answer[25] != std::byte{5} || vtr::load_le32(&answer[20]) != 0) {
      host_->violations.emplace_back("time service: not an answer");
      return;
    }
    if (vtr::load_le16(&answer[12]) == 0)
      hear_version(channel, answer);
  }
  void hear_version(host_channel& channel, const std::vector<std::byte>& answer) {
    agreed = 0;
    if (answer.size() < 44 || vtr::load_le16(&answer[18]) != 16) {
      host_->violations.emplace_back("time service: a short answer to the versions");
      return;
    }
    if (vtr::load_le16(&answer[28]) == 0)
      return; // it understands none
    agreed = vtr::load_le16(&answer[40]);
    if (std::ranges::count(frameworks, vtr::load_le16(&answer[36])) == 0 ||
        std::ranges::count(kinds, agreed) == 0)
      host_->violations.emplace_back("time service: a version that was not named");
    if (!timeless)
      send_reading(channel.relid, session_, reading_delay, reading_flags);
  }
  // A reading after `delay`, and the next after that, while the channel stays open.
  void send_reading(std::uint32_t relid, int session, vtr::time::duration delay,
                    std::uint8_t flags) {
    loop_->after(delay, [this, relid, session, flags] {
      host_channel* const channel = host_->channel_of(device);
      if (session != session_ || channel == nullptr || !channel->open)
        return;
      send(*channel, reading(agreed, unix_ns_at_zero + loop_->now().ns, loop_->now(), flags));
      send_reading(relid, session, vtr::time::seconds(5), 2);
    });
  }

  vmbus_host* host_;
  virtual_loop* loop_;
  int session_ = 0;
  std::uint64_t transaction_ = 0;
};

} // namespace vtr::hyperv::testing

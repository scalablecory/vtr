// A simulated shutdown service, on the simulated VMBus host (vmbus_host.hpp), for tests of
// shutdown.hpp and of programs that are told to go. The sources are in decision 0265.
//
// Models: the negotiation of versions once the channel is open; a wish, sent when it was asked for
// and a version is agreed, or kept until then, as OpenVMM's service does; the guest's answer; and
// that a restart is asked for only from version 3.1 on.
// Faults: a service that says nothing; messages edited before they go.
// What a guest must not do is recorded in the host's `violations`: an answer that is not one, or
// that agrees on a version the service did not name.
#pragma once

#include "vmbus_host.hpp"
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv::testing {

// The service. Its `device` is what a test offers on the host, which must outlive it.
class shutdown_service {
public:
  static constexpr std::uint32_t forced = 1, restart = 2, hibernate = 4;

  explicit shutdown_service(vmbus_host& host) : host_(&host) {
    device.type = vtr::hyperv::shutdown_class;
    device.on_open = [this](vmbus_host&, host_channel& channel) {
      ++opened;
      agreed = {};
      if (!silent)
        send(channel, negotiation());
    };
    device.on_close = [this](vmbus_host&, host_channel&) { agreed = {}; };
    device.on_packet = [this](vmbus_host&, host_channel& channel, const host_packet& packet) {
      hear(channel, packet.payload);
    };
  }
  shutdown_service(const shutdown_service&) = delete;
  shutdown_service& operator=(const shutdown_service&) = delete;

  // Somebody chooses "Shut Down" (0), or what `flags` say, now.
  void ask(std::uint32_t flags = 0) {
    wish_ = flags;
    if (host_channel* const channel = host_->channel_of(device);
        channel != nullptr && channel->open && agreed.first != 0)
      send_wish(*channel);
  }

  host_device device;

  // --- how this host does things -------------------------------------------------------
  using version_type = std::pair<std::uint16_t, std::uint16_t>; // major, minor
  std::vector<version_type> frameworks = {{3, 0}, {1, 0}};
  std::vector<version_type> kinds = {{3, 2}, {3, 1}, {3, 0}, {1, 0}};

  // --- faults --------------------------------------------------------------------------
  bool silent = false;
  std::function<void(std::vector<std::byte>&)> edit = [](std::vector<std::byte>&) {};

  // --- what a test reads ---------------------------------------------------------------
  int opened = 0;
  version_type agreed;               // {0, 0}: none
  std::vector<std::uint32_t> status; // of the guest's answers to wishes: 0 is a yes
  vtr::time::instant answered_at{};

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
      for (const auto& [major, minor] : *list) {
        vtr::store_le16(at, major);
        vtr::store_le16(at + 2, minor);
        at += 4;
      }
    return message(0, body);
  }
  // With its text of 2048 bytes, as every host sends it.
  [[nodiscard]] static std::vector<std::byte> wish(std::uint32_t flags) {
    std::vector<std::byte> body(12 + 2048);
    vtr::store_le32(body.data() + 8, flags);
    return message(3, body);
  }

private:
  void send(host_channel& channel, std::vector<std::byte> bytes) {
    edit(bytes);
    (void)host_->send(channel, 6, 1, ++transaction_, {}, bytes);
  }
  void send_wish(host_channel& channel) {
    const std::uint32_t flags = *std::exchange(wish_, std::nullopt);
    if ((flags & restart) != 0 && agreed < version_type{3, 1})
      return; // the host does not offer it
    send(channel, wish(flags));
  }
  void hear(host_channel& channel, const std::vector<std::byte>& answer) {
    if (answer.size() < 28 || answer[25] != std::byte{5}) {
      host_->violations.emplace_back("shutdown service: not an answer");
      return;
    }
    if (vtr::load_le16(&answer[12]) != 0) {
      status.push_back(vtr::load_le32(&answer[20]));
      answered_at = host_->clock().now();
      return;
    }
    agreed = {};
    if (answer.size() < 44 || vtr::load_le16(&answer[18]) != 16) {
      host_->violations.emplace_back("shutdown service: a short answer to the versions");
      return;
    }
    if (vtr::load_le16(&answer[28]) == 0)
      return; // it understands none
    agreed = {vtr::load_le16(&answer[40]), vtr::load_le16(&answer[42])};
    if (std::ranges::count(kinds, agreed) == 0)
      host_->violations.emplace_back("shutdown service: a version that was not named");
    if (wish_)
      send_wish(channel);
  }

  vmbus_host* host_;
  std::optional<std::uint32_t> wish_; // chosen, and not sent yet
  std::uint64_t transaction_ = 0;
};

} // namespace vtr::hyperv::testing

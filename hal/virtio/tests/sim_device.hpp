// The simulated virtio-net device (vtr/virtio/testing/sim_net_model.hpp) that also cuts large
// frames, with netstack's reference (net::segment_tcp_frame). A test of it declares netstack.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>
#include <vtr/net/segmentation.hpp>
#include <vtr/virtio/testing/sim_net_model.hpp>

namespace vtr::virtio::testing {

// The device (above).
class sim_net_device final : public sim_net_model {
public:
  using sim_net_model::sim_net_model;

private:
  // A frame with gso_type set (VIRTIO 1.2 5.1.6.2): the driver's header checked against
  // 5.1.6.2.1, then the frame cut as a device would, each piece into `sent`. A frame breaking a
  // rule is recorded as a violation and dropped.
  void segment(const std::byte* hdr, const std::vector<std::byte>& frame,
               std::uint16_t pair) override {
    ++gso_frames;
    const auto type = std::to_integer<std::uint8_t>(hdr[1]);
    std::uint16_t hdr_len, gso_size, start, off;
    std::memcpy(&hdr_len, hdr + 2, 2);
    std::memcpy(&gso_size, hdr + 4, 2);
    std::memcpy(&start, hdr + 6, 2);
    std::memcpy(&off, hdr + 8, 2);
    const bool v4 = type == 1, v6 = type == 4;
    if (!v4 && !v6)
      return violation("a gso_type this device does not take (5.1.6.2.1)");
    if (!(driver_features & (v4 ? feature::net_host_tso4 : feature::net_host_tso6)))
      return violation("gso_type without its HOST_TSO feature (5.1.6.2.1)");
    if (!(std::to_integer<int>(hdr[0]) & 1))
      return violation("gso_type without NEEDS_CSUM (5.1.6.2.1)");
    if (gso_size == 0)
      return violation("gso_type with a gso_size of 0 (5.1.6.2.1)");
    const std::size_t ip_len =
        v4 ? std::size_t{std::to_integer<std::uint8_t>(frame[14]) & 0xfu} * 4 : 40;
    const std::size_t tcp = 14 + ip_len;
    if (frame.size() < tcp + 20 || start != tcp || off != 16)
      return violation("csum_start and csum_offset do not name the TCP checksum");
    const std::size_t headers =
        tcp + std::size_t{std::to_integer<std::uint8_t>(frame[tcp + 12])} / 16 * 4;
    if (hdr_len < headers)
      return violation("hdr_len shorter than the headers (5.1.6.2.1)");
    if (!net::partial_checksum_ok(frame))
      return violation("the checksum field is not the pseudo-header sum (5.1.6.2.1)");
    std::vector<std::byte> scratch(headers + gso_size);
    net::segment_tcp_frame(frame, gso_size, scratch, [&](std::span<const std::byte> piece) {
      sent.emplace_back(piece.begin(), piece.end());
      sent_pair.push_back(pair);
      ++gso_pieces;
    });
  }
};
static_assert(transport<sim_net_device>);

} // namespace vtr::virtio::testing

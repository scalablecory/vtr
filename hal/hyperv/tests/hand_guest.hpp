// A guest that drives a network adapter with several channels by hand, one message at a time, on
// the simulated switch port of netvsp_model.hpp. What a test of the model needs, and no driver:
// nothing here decides, retries or waits longer than it is told. Also the frames that such a
// test sends.
#pragma once

#include "vmbus_fixture.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/hyperv/netvsc_message.hpp>
#include <vtr/hyperv/testing/netvsp_model.hpp>

namespace model {

// The key of Microsoft's published values.
inline constexpr std::array<std::uint8_t, 40> published_key = {
    0x6d, 0x5a, 0x56, 0xda, 0x25, 0x5b, 0x0e, 0xc2, 0x41, 0x67, 0x25, 0x3d, 0x43, 0xa3,
    0x8f, 0xb0, 0xd0, 0xca, 0x2b, 0xcb, 0xae, 0x7b, 0x30, 0xb4, 0x77, 0xcb, 0x2d, 0xa3,
    0x80, 0x30, 0xf2, 0x0c, 0x6a, 0x42, 0xb7, 0x3b, 0xbe, 0xac, 0x01, 0xfa};

// Every kind of hash that the switch names, and UDP's.
inline constexpr std::uint32_t tcp_kinds = 0x1700, udp_kinds = 0xc000;

// NDIS_RECEIVE_SCALE_PARAMETERS, revision 2: the head, the table, the key.
inline std::vector<std::byte> parameters(const std::vector<std::uint32_t>& table,
                                         std::uint32_t kinds, std::uint16_t flags = 0) {
  const std::size_t table_bytes = table.size() * 4;
  std::vector<std::byte> out(40 + table_bytes + published_key.size());
  out[0] = std::byte{0x89};
  out[1] = std::byte{2};
  vtr::store_le16(out, 2, 40);
  vtr::store_le16(out, 4, flags);
  vtr::store_le32(out, 8, 1 | kinds);
  vtr::store_le16(out, 12, static_cast<std::uint16_t>(table_bytes));
  vtr::store_le32(out, 16, 40);
  vtr::store_le16(out, 20, static_cast<std::uint16_t>(published_key.size()));
  vtr::store_le32(out, 24, static_cast<std::uint32_t>(40 + table_bytes));
  for (std::size_t i = 0; i < table.size(); ++i)
    vtr::store_le32(out, 40 + 4 * i, table[i]);
  std::ranges::copy(std::as_bytes(std::span(published_key)),
                    out.begin() + static_cast<std::ptrdiff_t>(40 + table_bytes));
  return out;
}

// An Ethernet frame of 60 bytes or more over IPv4. `fragment` is that header field.
inline frame_bytes ipv4_frame(std::uint8_t protocol, std::array<std::uint8_t, 4> source,
                              std::uint16_t source_port, std::array<std::uint8_t, 4> destination,
                              std::uint16_t destination_port, std::uint16_t fragment = 0) {
  frame_bytes out(60);
  vtr::store_be16(out, 12, 0x0800);
  out[14] = std::byte{0x45};
  vtr::store_be16(out, 20, fragment);
  out[23] = std::byte{protocol};
  for (std::size_t i = 0; i < 4; ++i) {
    out[26 + i] = std::byte{source[i]};
    out[30 + i] = std::byte{destination[i]};
  }
  vtr::store_be16(out, 34, source_port);
  vtr::store_be16(out, 36, destination_port);
  return out;
}
// The flow with number `flow`, from a port of its own.
inline frame_bytes numbered(std::uint32_t flow, std::uint8_t protocol = 6) {
  return ipv4_frame(protocol, {10, 0, 0, 2}, static_cast<std::uint16_t>(1024 + flow), {10, 0, 0, 1},
                    80);
}

struct hand_guest : bus_fixture<24, 24> {
  // A packet as the guest read it.
  struct packet {
    std::uint32_t channel = 0;
    std::uint16_t type = 0;
    std::uint64_t transaction = 0;
    words payload, descriptor;
  };
  struct arrived {
    std::uint32_t channel = 0;
    frame_bytes bytes;
  };

  netvsp port{host};
  std::vector<std::unique_ptr<hv::vmbus_channel>> lanes; // by number; null: not open
  std::vector<packet> got;                               // what was no frame and no RNDIS
  std::vector<arrived> frames;
  std::vector<words> controls; // RNDIS messages
  bool completes = true;       // what it receives, at once
  std::vector<packet> uncompleted;
  std::uint64_t transactions = 100;
  std::uint32_t requests = 0;

  hand_guest() { host.add(port.device); }
  // However a test ends, the guest leaves in the order that the host wants.
  ~hand_guest() {
    if (bus->connected()) {
      leave();
      CHECK_EQ(disconnect(), std::string("ok"));
    }
    returned.reset();
  }

  // Lets the host answer, and reads everything.
  void turn(vtr::time::duration span = vtr::time::milliseconds(1)) {
    pass(span);
    std::array<std::byte, 1024> into;
    for (std::uint32_t number = 0; number < lanes.size(); ++number)
      while (lanes[number] && !lanes[number]->ended()) {
        const auto next = lanes[number]->try_receive(into);
        if (!next)
          break;
        take({number, static_cast<std::uint16_t>(next->type), next->transaction,
              words_of(next->payload), words_of(next->descriptor)});
      }
  }

  // An NVSP message on a channel, with or without an answer: empty when none came.
  std::optional<words> say(words message, bool answered = true, std::uint32_t number = 0) {
    message.resize(10);
    const std::uint64_t id = ++transactions;
    CHECK(lanes[number]->try_send({.completion_requested = answered,
                                   .transaction = id,
                                   .payload = std::as_bytes(std::span(message))}));
    turn();
    return answer_to(id);
  }
  std::optional<words> answer_to(std::uint64_t id) const {
    for (const packet& each : got)
      if (each.type == 11 && each.transaction == id)
        return each.payload;
    return std::nullopt;
  }

  // An RNDIS message on a channel, whose packet's completion has to come. The number of the
  // packet.
  std::uint64_t send(std::span<const std::byte> message, bool control, std::uint32_t number = 0) {
    pages_out.push_back(std::make_unique<hv::page>());
    std::ranges::copy(message, pages_out.back()->bytes);
    // One range: its length, from its page's start, and the page's number.
    const std::array<std::uint64_t, 3> where = {
        std::uint64_t{1} << 32, message.size(),
        reinterpret_cast<std::uintptr_t>(pages_out.back()->bytes) / 4096};
    const words carrier = {107, control ? 1u : 0u, 0xffffffff, 0, 0, 0, 0, 0, 0, 0};
    const std::uint64_t id = ++transactions;
    CHECK(lanes[number]->try_send({.type = hv::packet_type::gpa_direct,
                                   .completion_requested = true,
                                   .transaction = id,
                                   .descriptor = std::as_bytes(std::span(where)),
                                   .payload = std::as_bytes(std::span(carrier))}));
    turn();
    return id;
  }
  // The reply to a control request, or empty.
  std::optional<words> request(std::span<const std::byte> message) {
    const std::size_t before = controls.size();
    (void)send(message, true);
    return controls.size() > before ? std::optional(controls.back()) : std::nullopt;
  }
  std::optional<words> query(std::uint32_t object, std::span<const std::byte> value = {}) {
    std::vector<std::byte> out(28 + value.size());
    write_head(out, {4, static_cast<std::uint32_t>(out.size()), ++requests, object,
                     static_cast<std::uint32_t>(value.size()), 20, 0});
    std::ranges::copy(value, out.begin() + 28);
    return request(out);
  }
  // The status that a SET came to, or empty.
  std::optional<std::uint32_t> set(std::uint32_t object, std::span<const std::byte> value) {
    std::vector<std::byte> out(28 + value.size());
    write_head(out, {5, static_cast<std::uint32_t>(out.size()), ++requests, object,
                     static_cast<std::uint32_t>(value.size()), 20, 0});
    std::ranges::copy(value, out.begin() + 28);
    const auto reply = request(out);
    return reply && (*reply)[0] == 0x80000005 ? std::optional((*reply)[3]) : std::nullopt;
  }
  std::optional<std::uint32_t> set_table(const std::vector<std::uint32_t>& table,
                                         std::uint32_t kinds = tcp_kinds) {
    return set(0x00010204, parameters(table, kinds));
  }
  std::optional<std::uint32_t> set_filter(std::uint32_t filter) {
    return set(0x0001010e, std::as_bytes(std::span(&filter, 1)));
  }
  std::uint64_t send_frame(const frame_bytes& frame, std::uint32_t number) {
    std::vector<std::byte> out(hv::rndis_packet_bytes + frame.size());
    (void)hv::write_rndis_packet(out, static_cast<std::uint32_t>(frame.size()), std::nullopt);
    std::ranges::copy(frame, out.begin() + hv::rndis_packet_bytes);
    return send(out, false, number);
  }

  // The first channel, up to RNDIS and without a filter, by version `nvsp` of the protocol.
  void start(std::uint32_t nvsp = 0x50000) {
    const hv::channel_offer offer = offered(hv::network_class);
    lanes.clear();
    lanes.push_back(std::make_unique<hv::vmbus_channel>(ex));
    CHECK_EQ(open(*lanes[0], offer), std::string("ok"));
    CHECK_EQ((say({1, nvsp, nvsp}).value_or(words(4)))[3], 1u);
    if (nvsp >= 0x30002)
      (void)say({125, 1514}, false);
    (void)say({100, 6, 30}, false);
    vtr::lease memory_for_frames = memory.take(64);
    receive_memory = memory_for_frames.storage();
    CHECK_EQ(share(offer, std::move(memory_for_frames)), std::string("ok"));
    receive_id = shared;
    CHECK_EQ((say({101, receive_id, 0xcafe}).value_or(words(2)))[1], 1u);
    std::array<std::byte, hv::rndis_request_bytes> hello{};
    CHECK(request(std::span(hello).first(hv::write_rndis_initialize(hello, ++requests, 0x4000)))
              .has_value());
  }

  // The offer of a further channel, if the host has made it.
  std::optional<hv::channel_offer> further_offer(std::uint32_t number) const {
    for (const hv::offer_slot& each : offers)
      if (each.live && !each.rescinded && each.offer.type == hv::network_class &&
          each.offer.subchannel == number)
        return each.offer;
    return std::nullopt;
  }
  std::vector<std::uint32_t> further_offers() const {
    std::vector<std::uint32_t> out;
    for (std::uint32_t number = 1; number < 16; ++number)
      if (further_offer(number))
        out.push_back(number);
    return out;
  }
  std::string open_further(std::uint32_t number) {
    if (lanes.size() <= number)
      lanes.resize(number + 1);
    auto fresh = std::make_unique<hv::vmbus_channel>(ex);
    const auto offer = further_offer(number);
    if (!offer)
      return "no offer";
    const std::string how = open(*fresh, *offer);
    if (how == "ok")
      lanes[number] = std::move(fresh);
    return how;
  }
  // The whole start: `count` channels in all, and the filter open.
  void start_with(std::uint32_t count) {
    start();
    if (count > 1)
      CHECK_EQ(say({133, 1, count - 1}).value_or(words{}).size(), std::size_t{8});
    turn();
    for (std::uint32_t number = 1; number < count; ++number)
      CHECK_EQ(open_further(number), std::string("ok"));
    CHECK_EQ(set_filter(1).value_or(1), 0u);
  }

  // Completes what the guest has kept, each on the channel it came on.
  void complete_all() {
    for (const packet& each : std::exchange(uncompleted, {}))
      complete(each, each.channel);
    turn();
  }
  void complete(const packet& of, std::uint32_t on) {
    if (lanes[on] && !lanes[on]->ended())
      CHECK(lanes[on]->try_send({.type = hv::packet_type::completion,
                                 .transaction = of.transaction,
                                 .payload = std::as_bytes(std::span(done))}));
  }
  std::string close_lane(std::uint32_t number) {
    const std::string how = close(*lanes[number]);
    returned.reset();
    lanes[number].reset();
    return how;
  }
  // The guest starts anew without a word to the host, which learns of it by the next contact.
  void begin_anew() {
    lanes.clear();
    receive_memory = nullptr;
    bus.emplace(ex, host, synic, offers, gpadls);
  }
  // Farewell, the further channels, the first, and the receive buffer.
  void leave() {
    port.release_sends();
    complete_all();
    if (!lanes.empty() && lanes[0] && !lanes[0]->ended()) {
      std::array<std::byte, hv::rndis_request_bytes> bye{};
      (void)send(std::span(bye).first(hv::write_rndis_halt(bye, ++requests)), true);
      (void)say({103, 0xcafe}, false);
    }
    for (std::uint32_t number = static_cast<std::uint32_t>(lanes.size()); number-- > 0;)
      if (lanes[number])
        CHECK_EQ(close_lane(number), std::string("ok"));
    lanes.clear();
    if (std::exchange(receive_memory, nullptr) != nullptr)
      CHECK_EQ(unshare(receive_id), std::string("ok"));
    returned.reset();
    turn();
  }

  // The channel of each frame that has come, in the order of arrival, and forgets them.
  std::vector<std::uint32_t> channels_of_frames() {
    std::vector<std::uint32_t> out;
    for (const arrived& each : std::exchange(frames, {}))
      out.push_back(each.channel);
    return out;
  }
  // The tables for sending that have come, and forgets them.
  std::vector<words> send_tables() {
    std::vector<words> out;
    for (const packet& each : got)
      if (each.type == 6 && each.payload.size() >= 26 && each.payload[0] == 134)
        out.emplace_back(each.payload.begin() + each.payload[2] / 4,
                         each.payload.begin() + each.payload[2] / 4 + each.payload[1]);
    std::erase_if(got, [](const packet& each) { return each.type == 6; });
    return out;
  }
  // Whether the host has recorded this breach and no other; then it is forgotten.
  bool breach(const std::string& text) {
    const std::vector<std::string> had = std::exchange(host.violations, {});
    for (const std::string& each : had)
      if (each != text)
        CHECK_EQ(each, text);
    return !had.empty();
  }

private:
  static constexpr std::array<std::uint32_t, 4> done = {108, 1, 0, 0};

  static words words_of(std::span<const std::byte> bytes) {
    words out(bytes.size() / 4);
    for (std::size_t i = 0; i < out.size(); ++i) // none of a packet without a descriptor
      out[i] = vtr::load_le32(bytes, 4 * i);
    return out;
  }
  static void write_head(std::span<std::byte> out, const std::array<std::uint32_t, 7>& head) {
    std::memcpy(out.data(), head.data(), sizeof head);
  }
  void take(packet next) {
    if (next.type != 7) {
      got.push_back(std::move(next));
      return;
    }
    for (std::uint32_t range = 0; range < next.descriptor[1]; ++range) {
      const std::byte* message = receive_memory + next.descriptor[3 + 2 * range];
      const std::byte* const end = message + next.descriptor[2 + 2 * range];
      words head(11);
      for (; message < end; message += head[1]) { // a message says its own length
        std::memcpy(head.data(), message, 44);
        if (head[0] == 1) {
          const std::byte* const frame = message + 8 + head[2];
          frames.push_back({next.channel, {frame, frame + head[3]}});
          continue;
        }
        words whole(head[1] / 4 + 1);
        std::memcpy(whole.data(), message, head[1]);
        controls.push_back(std::move(whole));
        break; // alone in its range, whose length may be the section's
      }
    }
    if (completes)
      complete(next, next.channel);
    else
      uncompleted.push_back(std::move(next));
  }

  std::vector<std::unique_ptr<hv::page>> pages_out; // the host reads them: kept to the end
  std::byte* receive_memory = nullptr;
  std::uint32_t receive_id = 0;
};

} // namespace model

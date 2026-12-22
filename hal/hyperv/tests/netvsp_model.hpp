// A simulated virtual switch port, on the simulated VMBus host (vmbus_host.hpp): NVSP and RNDIS
// as a host speaks them, for tests of the network driver. The sources are in decision 0202.
//
// Models: version negotiation; the order of the set-up messages, which OpenVMM enforces; the
// shared receive buffer and its sections, a section being the host's until it lends it and
// again once the guest completes the packet; frames both ways, tags beside them; control
// requests, one at a time; the packet filter; the farewell.
// Where hosts differ, a member picks: how a version is refused, whether lengths are exact or
// the whole section's, where the frame lies in its message, how many messages share a range
// and how many ranges a packet, where an indication's buffer is.
// Faults: a request or message left unanswered; sends held back; answers edited before they
// go; a link that loses, repeats, reorders or damages frames.
// What a guest must not do is recorded in the host's `violations`, among it changing a frame
// the host has not completed.
// Does not model: send buffers, subchannels, offloads, accelerated networking.
#pragma once

#include "vmbus_host.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/hyperv/netvsc_message.hpp>

namespace model {

using frame_bytes = std::vector<std::byte>;
using words = std::vector<std::uint32_t>;

class netvsp {
public:
  explicit netvsp(vmbus_host& host) : host_(&host) {
    device.type = vtr::hyperv::network_class;
    device.instance.bytes[0] = 7;
    device.on_open = [this](vmbus_host&, host_channel&) { forget(); };
    device.on_close = [this](vmbus_host&, host_channel&) { forget(); };
    device.on_packet = [this](vmbus_host&, host_channel&, const host_packet& packet) {
      take(packet);
    };
    device.on_space = [this](vmbus_host&, host_channel&) { flush(); };
  }

  host_device device;

  // --- how this host does things -------------------------------------------------------
  std::set<std::uint32_t> versions = {0x2, 0x30002, 0x40000, 0x50000, 0x60000, 0x60001};
  std::uint32_t refused_status = 0; // of an unknown version: OpenVMM's 0, or Hyper-V's 2
  bool whole_sections = true;       // lengths cover the section (OpenVMM), or are exact
  std::uint32_t data_at = 256;      // from the message's start; at least 44, or 60 with a tag
  std::uint32_t section_bytes = 0;  // 0: what the MTU needs, as OpenVMM reckons
  std::size_t messages_per_range = 1, ranges_per_packet = 64;
  bool status_outside_length = false; // an indication's buffer is not in the message's length
  bool one_range_headers = true;      // drops a message whose header is in several ranges
  std::array<std::uint8_t, 6> mac = {0x00, 0x15, 0x5d, 1, 2, 3};
  std::uint32_t max_frame = 1500, media = 0;

  // --- faults --------------------------------------------------------------------------
  std::set<std::uint32_t> mute_nvsp, mute_rndis;       // by the type of the guest's message
  std::map<std::uint32_t, std::uint32_t> rndis_status; // by object; 2: INITIALIZE, 8: KEEPALIVE
  std::function<void(words&)> edit;                    // every NVSP answer and RNDIS reply
  std::uint32_t send_status = 1;                       // of the completions of what the guest sends
  bool hold_sends = false;                             // completes none until release_sends
  bool keep_control = false; // answers control messages, but never completes their packets
  bool ignore_filter = false;
  unsigned lose_every = 0, repeat_every = 0, damage_every = 0, swap_every = 0; // frames, 0: none

  // --- what a test reads ---------------------------------------------------------------
  std::deque<frame_bytes> sent;           // by the guest, tags in place
  std::vector<std::uint32_t> heard;       // the types of NVSP messages, and of RNDIS + 1000
  std::vector<std::uint32_t> proposed;    // versions
  std::vector<std::uint32_t> completions; // the statuses of the guest's
  std::vector<std::byte> offloads;
  std::uint32_t version = 0, mtu = 1514, capabilities = 0, filter = 0;
  std::array<std::uint32_t, 2> ndis{};
  std::vector<std::uint32_t> keepalives_answered; // the host's own, by the guest
  std::vector<std::uint32_t> keepalives_heard;    // the guest's, answered or not: their ids
  bool initialized = false;
  int no_section = 0; // frames that came while the guest had every section
  [[nodiscard]] std::size_t sections_lent() const { return lent_count_; }
  [[nodiscard]] std::size_t sections() const { return sections_.size(); }
  [[nodiscard]] std::size_t sends_held() const { return held_.size(); }
  host_channel* channel() { return host_->channel_of(device); }

  // --- what a test does ----------------------------------------------------------------
  // Frames that come together, in one packet if the host does that.
  void arrive(std::vector<frame_bytes> frames) {
    frames = through_link(std::move(frames));
    if (filter == 0 && !ignore_filter)
      return;
    for (std::size_t i = 0; i < frames.size();) {
      std::vector<std::array<std::uint32_t, 2>> ranges;
      std::vector<std::size_t> used;
      while (i < frames.size() && ranges.size() < ranges_per_packet) {
        std::vector<std::byte> bytes;
        const std::size_t first = i;
        while (i < frames.size() && i - first < messages_per_range) {
          const auto message = packet_message(frames[i]);
          bytes.insert(bytes.end(), message.begin(), message.end());
          ++i;
        }
        const auto section = lend(bytes);
        if (!section) {
          no_section += static_cast<int>(i - first);
          continue;
        }
        used.push_back(*section);
        const auto length = static_cast<std::uint32_t>(whole_sections ? part_ : bytes.size());
        ranges.push_back({length, static_cast<std::uint32_t>(*section * part_)});
      }
      if (!used.empty())
        transfer(ranges, std::move(used), 0);
    }
  }
  void arrive(frame_bytes frame) {
    std::vector<frame_bytes> one;
    one.push_back(std::move(frame));
    arrive(std::move(one));
  }
  // A control message of the host's own.
  void say_rndis(const words& message, std::size_t outside = 0) {
    std::vector<std::byte> bytes(message.size() * 4 + outside, std::byte{0x5a});
    std::memcpy(bytes.data(), message.data(), message.size() * 4);
    const auto section = lend(bytes);
    if (!section) {
      ++no_section;
      return;
    }
    transfer(
        {{static_cast<std::uint32_t>(bytes.size()), static_cast<std::uint32_t>(*section * part_)}},
        {*section}, 1);
  }
  void say_link(bool up) {
    media = up ? 0 : 1;
    const std::uint32_t status = up ? 0x4001000b : 0x4001000c;
    // The buffer's offset is from the status field.
    say_rndis({7, status_outside_length ? 20u : 28u, status, 8, 12}, 8);
  }
  void say_keepalive(std::uint32_t id) { say_rndis({8, 12, id}); }
  // A packet of frames, exactly as given.
  void transfer(const std::vector<std::array<std::uint32_t, 2>>& ranges,
                std::vector<std::size_t> used, std::uint32_t kind, std::uint16_t buffer = 0xcafe,
                std::optional<std::uint32_t> count = std::nullopt) {
    // As OpenVMM, whose transaction id is that of the packet's first section, 0 included.
    const std::uint64_t id = used.empty() ? next_id_++ : used.front();
    std::vector<std::uint32_t> descriptor = {
        buffer, count.value_or(static_cast<std::uint32_t>(ranges.size()))};
    for (const auto& range : ranges)
      descriptor.insert(descriptor.end(), range.begin(), range.end());
    lent_count_ += used.size();
    transfers_[id] = std::move(used);
    say(7, 1, id, descriptor, {107, kind, 0xffffffff, 0});
  }
  // Any packet of the host's.
  void say(std::uint16_t type, std::uint16_t flags, std::uint64_t id, const words& descriptor,
           words payload) {
    payload.resize(version == 0x60001 ? 10 : 8);
    outbox_.push_back([=, this](host_channel& to) {
      return host_->send(to, type, flags, id, std::as_bytes(std::span(descriptor)),
                         std::as_bytes(std::span(payload)));
    });
    flush();
  }
  // Completes the sends held back, or the first `count`.
  void release_sends(std::size_t count = ~std::size_t{0}) {
    while (count-- != 0 && !held_.empty()) {
      const send_type done = std::move(held_.front());
      held_.pop_front();
      if (gather(done.memory) != done.copy)
        host_->violations.emplace_back("a frame changed before it was completed");
      say(11, 0, done.id, {}, {108, send_status});
    }
  }
  // Lets go of a send held back that a test completes itself: its memory is the guest's again.
  void forget_send(std::uint64_t id) {
    std::erase_if(held_, [&](const send_type& each) { return each.id == id; });
  }
  // Byte `at` of the receive buffer, which the host may write at any time.
  std::byte* receive_byte(std::size_t at) { return host_->shared(receive_gpadl_, at); }

private:
  struct part {
    const std::byte* from;
    std::size_t bytes;
  };
  struct send_type {
    std::uint64_t id = 0;
    std::vector<part> memory;
    std::vector<std::byte> copy;
  };

  void violation(const char* what) { host_->violations.emplace_back(what); }

  void forget() {
    version = filter = 0;
    mtu = 1514;
    initialized = revoked_ = false;
    configured_ = named_ = false;
    receive_gpadl_ = 0;
    sections_.clear();
    transfers_.clear();
    lent_count_ = 0;
    held_.clear();
    outbox_.clear();
  }
  void flush() {
    host_channel* const to = channel();
    while (to != nullptr && to->open && !outbox_.empty() && outbox_.front()(*to))
      outbox_.pop_front();
  }

  std::vector<frame_bytes> through_link(std::vector<frame_bytes> frames) {
    std::vector<frame_bytes> out;
    for (frame_bytes& frame : frames) {
      ++link_count_;
      const auto now = [this](unsigned every) { return every != 0 && link_count_ % every == 0; };
      if (now(lose_every))
        continue;
      if (now(damage_every))
        frame.back() ^= std::byte{1};
      if (now(repeat_every))
        out.push_back(frame);
      out.push_back(std::move(frame));
      if (now(swap_every) && out.size() > 1)
        std::swap(out[out.size() - 1], out[out.size() - 2]);
    }
    return out;
  }

  // A frame as an RNDIS message, its tag beside it.
  std::vector<std::byte> packet_message(const frame_bytes& frame) const {
    const bool tagged =
        frame.size() >= 18 && frame[12] == std::byte{0x81} && frame[13] == std::byte{0};
    const std::size_t data = frame.size() - (tagged ? 4 : 0);
    const std::size_t length = whole_sections && messages_per_range == 1
                                   ? std::max<std::size_t>(part_, data_at + data)
                                   : data_at + data;
    std::vector<std::byte> out(length, std::byte{0x77});
    std::array<std::uint32_t, 11> head{1, static_cast<std::uint32_t>(length), data_at - 8,
                                       static_cast<std::uint32_t>(data)};
    if (tagged) {
      const unsigned tci =
          std::to_integer<unsigned>(frame[14]) << 8 | std::to_integer<unsigned>(frame[15]);
      const std::array<std::uint32_t, 4> entry{
          16, 6, 12, tci >> 13 | (tci >> 12 & 1) << 3 | (tci & 0xfff) << 4};
      head[7] = 36;
      head[8] = 16;
      std::memcpy(out.data() + 44, entry.data(), 16);
    }
    std::memcpy(out.data(), head.data(), 44);
    std::memcpy(out.data() + data_at, frame.data(), tagged ? 12 : data);
    if (tagged)
      std::memcpy(out.data() + data_at + 12, frame.data() + 16, data - 12);
    return out;
  }

  std::optional<std::size_t> lend(std::span<const std::byte> bytes) {
    const auto found = std::ranges::find(sections_, false);
    if (found == sections_.end() || bytes.size() > part_)
      return std::nullopt;
    *found = true;
    const auto section = static_cast<std::size_t>(found - sections_.begin());
    for (std::size_t i = 0; i < bytes.size(); ++i)
      *receive_byte(section * part_ + i) = bytes[i];
    return section;
  }

  void take(const host_packet& packet) {
    if (packet.type == 11)
      return completed(packet);
    if (packet.payload.size() < 32)
      return violation("a message too short to be answered");
    words message(10);
    std::memcpy(message.data(), packet.payload.data(),
                std::min<std::size_t>(packet.payload.size(), 40));
    heard.push_back(message[0]);
    if (revoked_)
      return violation("a message after the receive buffer was revoked");
    const bool answered = (packet.flags & 1) != 0;
    if (packet.type == 9 && message[0] == 107)
      return rndis(packet, message, answered);
    if (packet.type != 6)
      return violation("a packet of the wrong type");
    nvsp(packet.transaction, message, answered);
  }

  void answer(std::uint64_t id, words message) {
    if (edit)
      edit(message);
    say(11, 0, id, {}, std::move(message));
  }

  // Any order but this ends the channel on OpenVMM.
  void nvsp(std::uint64_t id, const words& message, bool answered) {
    const bool mute = mute_nvsp.contains(message[0]);
    switch (message[0]) {
    case 1:
      if (version != 0 || !answered || message[1] != message[2])
        violation("a version proposed out of place");
      proposed.push_back(message[1]);
      if (versions.contains(message[1]))
        version = message[1];
      if (!mute)
        answer(id, {2, 0, 34, version != 0 ? 1 : refused_status});
      return;
    case 125:
      if (version < 0x30002 || configured_ || receive_gpadl_ != 0)
        violation("a configuration out of place");
      configured_ = true;
      mtu = message[1];
      capabilities = message[3];
      return;
    case 100:
      if (version == 0 || named_)
        violation("an NDIS version out of place");
      named_ = true;
      ndis = {message[1], message[2]};
      return;
    case 101:
      if (!named_ || (version >= 0x30002 && !configured_) || receive_gpadl_ != 0 || !answered ||
          (message[2] & 0xffff) != 0xcafe || host_->shared_bytes(message[1]) == 0)
        return violation("a receive buffer out of place");
      receive_gpadl_ = message[1];
      part_ = section_bytes != 0 ? section_bytes : 256 + mtu + 36;
      sections_.assign(host_->shared_bytes(receive_gpadl_) / part_, false);
      if (!mute)
        answer(id, {102, 1, 1, 0, part_, static_cast<std::uint32_t>(sections_.size()),
                    static_cast<std::uint32_t>(sections_.size() * part_)});
      return;
    case 103:
      if (receive_gpadl_ == 0 || (message[1] & 0xffff) != 0xcafe || !transfers_.empty())
        violation("a revoke out of place");
      revoked_ = true; // and nothing after it is read
      return;
    default:
      violation("an unknown NVSP message");
    }
  }

  // The memory a packet's descriptor lists.
  std::vector<std::vector<part>> ranges_of(const host_packet& packet) {
    std::vector<std::vector<part>> out;
    const std::span<const std::byte> bytes(packet.descriptor);
    const auto number = [&](std::size_t at) {
      std::uint64_t value = 0;
      if (at + 8 <= bytes.size())
        std::memcpy(&value, bytes.data() + at, 8);
      return value;
    };
    std::size_t at = 8;
    for (std::uint64_t range = 0; range < number(0) >> 32; ++range) {
      std::size_t left = number(at) & 0xffffffff, offset = number(at) >> 32;
      at += 8;
      if (offset >= 4096 || left == 0)
        violation("a malformed range");
      auto& parts = out.emplace_back();
      while (left != 0 && at + 8 <= bytes.size()) {
        const std::size_t here = std::min<std::size_t>(left, 4096 - offset);
        parts.push_back({reinterpret_cast<const std::byte*>(number(at) * 4096) + offset, here});
        left -= here;
        offset = 0;
        at += 8;
      }
      if (left != 0)
        violation("a range without its pages");
    }
    if (at != bytes.size())
      violation("a descriptor longer than its ranges");
    return out;
  }
  static std::vector<std::byte> gather(const std::vector<part>& parts) {
    std::vector<std::byte> out;
    for (const part& each : parts)
      out.insert(out.end(), each.from, each.from + each.bytes);
    return out;
  }

  void rndis(const host_packet& packet, const words& carrier, bool answered) {
    const auto ranges = ranges_of(packet);
    send_type sending{.id = packet.transaction, .memory = {}, .copy = {}};
    for (const auto& range : ranges)
      sending.memory.insert(sending.memory.end(), range.begin(), range.end());
    sending.copy = gather(sending.memory);
    std::vector<std::byte>& bytes = sending.copy;
    if (!answered || carrier[2] != 0xffffffff || !(receive_gpadl_ != 0) || bytes.size() < 12)
      return violation("an RNDIS packet out of place");
    bytes.resize(std::max<std::size_t>(bytes.size(), 44));
    words message(bytes.size() / 4);
    std::memcpy(message.data(), bytes.data(), message.size() * 4);
    bytes = gather(sending.memory);
    heard.back() = 1000 + message[0];
    if (message[0] == 8)
      keepalives_heard.push_back(message[2]);
    if (message[1] != bytes.size())
      violation("an RNDIS message of the wrong length");
    if ((carrier[1] == 0) != (message[0] == 1))
      violation("an RNDIS message on the wrong kind of channel");
    std::uint32_t status = send_status;
    if (message[0] == 1) {
      const std::size_t header = message[2] + std::size_t{8};
      std::size_t first = 0;
      for (const part& each : ranges.front())
        first += each.bytes;
      if (one_range_headers && first < header)
        status = 2; // dropped, as Hyper-V does
      else
        frame(message, bytes);
      if (hold_sends) {
        held_.push_back(std::move(sending));
        return;
      }
    }
    if (message[0] == 1 || !keep_control)
      say(11, 0, packet.transaction, {}, {108, status});
    if (message[0] != 1 && status == 1 && !mute_rndis.contains(message[0]))
      control(message, bytes);
  }

  void frame(const words& message, std::span<const std::byte> bytes) {
    const std::size_t at = message[2] + std::size_t{8}, length = message[3];
    if (!initialized || length == 0 || at + length != bytes.size() || length > mtu ||
        message[4] != 0 || message[5] != 0 || message[6] != 0 || message[9] != 0)
      return violation("a malformed frame");
    frame_bytes wire(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.end());
    if (wire.size() >= 14 && wire[12] == std::byte{0x81} && wire[13] == std::byte{0})
      return violation("a tag left in the frame");
    if (message[8] != 0) {
      std::array<std::uint32_t, 4> entry{};
      if (message[7] != 36 || message[8] != 16)
        return violation("malformed packet information");
      std::memcpy(entry.data(), bytes.data() + 44, 16);
      if (entry[0] != 16 || entry[1] != 6 || entry[2] != 12)
        return violation("malformed packet information");
      const std::uint32_t tci =
          (entry[3] & 7) << 13 | (entry[3] >> 3 & 1) << 12 | (entry[3] >> 4 & 0xfff);
      const std::array<std::byte, 4> tag = {std::byte{0x81}, std::byte{0},
                                            static_cast<std::byte>(tci >> 8),
                                            static_cast<std::byte>(tci)};
      wire.insert(wire.begin() + 12, tag.begin(), tag.end());
    }
    sent.push_back(std::move(wire));
  }

  void control(const words& message, std::span<const std::byte> bytes) {
    const auto status_for = [this](std::uint32_t object) {
      const auto found = rndis_status.find(object);
      return found == rndis_status.end() ? 0 : found->second;
    };
    const auto reply = [this](words out) {
      if (edit)
        edit(out);
      say_rndis(out);
    };
    const std::uint32_t id = message[2];
    switch (message[0]) {
    case 2:
      if (initialized || message[3] != 1 || message[4] != 0)
        violation("an INITIALIZE out of place");
      initialized = true;
      return reply({0x80000002, 52, id, status_for(2), 1, 0, 1, 0, 8, 0x4000, 3, 0, 0});
    case 3:
      if (!initialized)
        violation("a HALT out of place");
      initialized = false;
      filter = 0;
      return;
    case 4: {
      const std::uint32_t object = message[3];
      // Hyper-V refuses the offset 0 that the specification has for a query without input.
      if (!initialized || message[4] != 0 || message[5] != 20)
        return reply({0x80000004, 24, id, 0xc0010015, 0, 0});
      if (status_for(object) != 0)
        return reply({0x80000004, 24, id, status_for(object), 0, 0});
      if (object == 0x01010101) {
        std::array<std::uint32_t, 2> address{};
        std::memcpy(address.data(), mac.data(), 6);
        return reply({0x80000004, 30, id, 0, 6, 16, address[0], address[1]});
      }
      if (object != 0x00010106 && object != 0x00010114)
        return violation("a query for an unknown object");
      return reply({0x80000004, 28, id, 0, 4, 16, object == 0x00010106 ? max_frame : media});
    }
    case 5: {
      const std::uint32_t object = message[3];
      const auto value = bytes.subspan(28);
      if (!initialized || message[5] != 20 || message[4] != value.size())
        violation("a malformed SET");
      if (object == 0x0001010e && status_for(object) == 0)
        filter = message[7];
      else if (object == 0xfc01020c)
        offloads.assign(value.begin(), value.end());
      return reply({0x80000005, 16, id, status_for(object)});
    }
    case 8:
      if (!initialized || bytes.size() != 12)
        violation("a KEEPALIVE out of place");
      return reply({0x80000008, 16, id, status_for(8)});
    case 0x80000008:
      keepalives_answered.push_back(id);
      return;
    default:
      violation("an unknown RNDIS message");
    }
  }

  // The guest is done with a packet's sections; what is in them may change from here on.
  void completed(const host_packet& packet) {
    const auto found = transfers_.find(packet.transaction);
    std::array<std::uint32_t, 2> message{};
    if (packet.payload.size() >= 8)
      std::memcpy(message.data(), packet.payload.data(), 8);
    if (found == transfers_.end() || message[0] != 108)
      return violation("a completion of nothing");
    completions.push_back(message[1]);
    lent_count_ -= found->second.size();
    for (const std::size_t section : found->second) {
      sections_[section] = false;
      for (std::size_t i = 0; i < part_; ++i)
        *receive_byte(section * part_ + i) = std::byte{0xee};
    }
    transfers_.erase(found);
  }

  vmbus_host* host_;
  bool configured_ = false, named_ = false, revoked_ = false;
  std::uint32_t receive_gpadl_ = 0, part_ = 0;
  std::vector<bool> sections_;                                  // lent to the guest
  std::map<std::uint64_t, std::vector<std::size_t>> transfers_; // not completed: their sections
  std::size_t lent_count_ = 0;
  std::uint64_t next_id_ = 1'000'000, link_count_ = 0;
  std::deque<send_type> held_;
  std::deque<std::function<bool(host_channel&)>> outbox_;
};

} // namespace model

// The bodies of netvsp_model.hpp's functions. Their declarations and contracts are in
// `../netvsp_model.hpp`, which includes this file at its end; included first, it includes
// netvsp_model.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/hyperv/testing/netvsp_model.hpp> // IWYU pragma: keep

namespace vtr::hyperv::testing {

inline netvsp::netvsp(vmbus_host& host) : host_(&host) {
  device.type = vtr::hyperv::network_class;
  device.instance.bytes[0] = 7;
  serve(device, 0);
}

inline void netvsp::arrive(std::vector<frame_bytes> frames) {
  frames = through_link(std::move(frames));
  if (filter == 0 && !ignore_filter)
    return;
  std::map<std::uint32_t, std::vector<frame_bytes>> by_channel;
  for (frame_bytes& frame : frames)
    by_channel[spread.channel_of(frame)].push_back(std::move(frame));
  for (const auto& [number, own] : by_channel)
    arrive_on(number, own);
}

inline void netvsp::arrive_on(std::uint32_t number, const std::vector<frame_bytes>& frames) {
  if (const host_channel* const to = channel(number); number != 0 && (to == nullptr || !to->open)) {
    no_channel += frames.size();
    return;
  }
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
      const auto section = lend(bytes, number);
      if (!section) {
        no_section += static_cast<int>(i - first);
        continue;
      }
      used.push_back(*section);
      const auto length = static_cast<std::uint32_t>(whole_sections ? part_ : bytes.size());
      ranges.push_back({length, static_cast<std::uint32_t>(*section * part_)});
    }
    if (!used.empty())
      transfer(ranges, std::move(used), 0, 0xcafe, std::nullopt, number);
  }
}

inline void netvsp::say_rndis(const words& message, std::size_t outside) {
  std::vector<std::byte> bytes(message.size() * 4 + outside, std::byte{0x5a});
  std::memcpy(bytes.data(), message.data(), message.size() * 4);
  const auto section = lend(bytes, 0);
  if (!section) {
    ++no_section;
    return;
  }
  transfer(
      {{static_cast<std::uint32_t>(bytes.size()), static_cast<std::uint32_t>(*section * part_)}},
      {*section}, 1);
}

inline void netvsp::transfer(const std::vector<std::array<std::uint32_t, 2>>& ranges,
                             std::vector<std::size_t> used, std::uint32_t kind,
                             std::uint16_t buffer, std::optional<std::uint32_t> count,
                             std::uint32_t number) {
  // As OpenVMM, whose transaction id is that of the packet's first section, 0 included.
  const std::uint64_t id = used.empty() ? next_id_++ : used.front();
  std::vector<std::uint32_t> descriptor = {
      buffer, count.value_or(static_cast<std::uint32_t>(ranges.size()))};
  for (const auto& range : ranges)
    descriptor.insert(descriptor.end(), range.begin(), range.end());
  lent_count_ += used.size();
  transfers_[id] = {.channel = number, .sections = std::move(used)};
  say(7, 1, id, descriptor, {107, kind, 0xffffffff, 0}, number);
}

inline void netvsp::forget() {
  ++guest_;
  gave_channels_ = false;
  spread.forget();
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

inline std::vector<frame_bytes> netvsp::through_link(std::vector<frame_bytes> frames) {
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

inline std::vector<std::byte> netvsp::packet_message(const frame_bytes& frame) const {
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
    const std::array<std::uint32_t, 4> entry{16, 6, 12,
                                             tci >> 13 | (tci >> 12 & 1) << 3 | (tci & 0xfff) << 4};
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

inline std::optional<std::size_t> netvsp::lend(std::span<const std::byte> bytes,
                                               std::uint32_t number) {
  const auto found = std::ranges::find(sections_, false);
  if (found == sections_.end() || bytes.size() > part_)
    return std::nullopt;
  if (divides_buffer) {
    std::size_t own = 0;
    for (const auto& [id, each] : transfers_)
      own += each.channel == number ? each.sections.size() : 0;
    if (own >= sections_.size() / (1 + offered_further_.size()))
      return std::nullopt;
  }
  *found = true;
  const auto section = static_cast<std::size_t>(found - sections_.begin());
  for (std::size_t i = 0; i < bytes.size(); ++i)
    *receive_byte(section * part_ + i) = bytes[i];
  return section;
}

inline void netvsp::take(const host_packet& packet, std::uint32_t number) {
  if (packet.type == 11)
    return completed(packet, number);
  if (packet.payload.size() < 32)
    return violation("a message too short to be answered");
  words message(10);
  std::memcpy(message.data(), packet.payload.data(),
              std::min<std::size_t>(packet.payload.size(), 40));
  heard.push_back(message[0]);
  if (revoked_)
    return violation("a message after the receive buffer was revoked");
  const bool answered = (packet.flags & 1) != 0;
  if (number != 0 && (message[0] != 107 || message[1] != 0))
    return violation("a message of the adapter's on a further channel");
  if (packet.type == 9 && message[0] == 107)
    return rndis(packet, message, answered, number);
  if (packet.type != 6)
    return violation("a packet of the wrong type");
  nvsp(packet.transaction, message, answered);
}

inline void netvsp::nvsp(std::uint64_t id, const words& message, bool answered) {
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
  case 133:
    return ask_channels(id, message, answered);
  default:
    violation("an unknown NVSP message");
  }
}

inline auto netvsp::ranges_of(const host_packet& packet) -> std::vector<std::vector<part>> {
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

inline void netvsp::rndis(const host_packet& packet, const words& carrier, bool answered,
                          std::uint32_t number) {
  const auto ranges = ranges_of(packet);
  send_type sending{.id = packet.transaction, .memory = {}, .copy = {}, .channel = number};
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
      frame(message, bytes, number);
    if (hold_sends) {
      held_.push_back(std::move(sending));
      return;
    }
  }
  if (message[0] == 1 || !keep_control)
    say(11, 0, packet.transaction, {}, {108, status}, number);
  if (message[0] == 1 || status != 1)
    return;
  asked_ = {message[0], message[0] == 4 || message[0] == 5 ? message[3] : 0};
  if (!mute_rndis.contains(asked_[0]) && !mute_rndis.contains(asked_[1]))
    control(message, bytes);
}

inline void netvsp::reply(words message) {
  if (edit)
    edit(message);
  vtr::time::duration delay{0};
  bool twice = false;
  for (const std::uint32_t each : asked_) {
    if (const auto found = late_rndis.find(each); found != late_rndis.end())
      delay = found->second;
    twice = twice || twice_rndis.contains(each);
  }
  later(delay, [this, twice, message = std::move(message)] {
    say_rndis(message);
    if (twice)
      say_rndis(message);
  });
}

inline void netvsp::frame(const words& message, std::span<const std::byte> bytes,
                          std::uint32_t number) {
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
  sent_on.push_back(number);
}

inline void netvsp::control(const words& message, std::span<const std::byte> bytes) {
  const auto status_for = [this](std::uint32_t object) {
    const auto found = rndis_status.find(object);
    return found == rndis_status.end() ? 0 : found->second;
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
    if (initialized && object == switch_spread::capabilities_object && status_for(object) == 0)
      return capabilities_asked(id, message, bytes);
    // Hyper-V refuses the offset 0 that the specification has for a query without input.
    if (!initialized || message[5] != 20 ||
        (message[4] != 0 && object != switch_spread::capabilities_object))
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
    else if (object == switch_spread::parameters_object && status_for(object) == 0)
      return reply({0x80000005, 16, id, take_table(value)});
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

inline void netvsp::completed(const host_packet& packet, std::uint32_t number) {
  const auto found = transfers_.find(packet.transaction);
  std::array<std::uint32_t, 2> message{};
  if (packet.payload.size() >= 8)
    std::memcpy(message.data(), packet.payload.data(), 8);
  if (found == transfers_.end() || message[0] != 108)
    return violation("a completion of nothing");
  if (found->second.channel != number)
    return violation("a completion on another channel than the packet's");
  completions.push_back(message[1]);
  lent_count_ -= found->second.sections.size();
  for (const std::size_t section : found->second.sections) {
    sections_[section] = false;
    for (std::size_t i = 0; i < part_; ++i)
      *receive_byte(section * part_ + i) = std::byte{0xee};
  }
  transfers_.erase(found);
}

} // namespace vtr::hyperv::testing

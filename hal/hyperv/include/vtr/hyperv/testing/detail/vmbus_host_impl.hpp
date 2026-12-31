// The bodies of vmbus_host.hpp's functions. Their declarations and contracts are in
// `../vmbus_host.hpp`, which includes this file at its end; included first, it includes
// vmbus_host.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/hyperv/testing/vmbus_host.hpp> // IWYU pragma: keep

namespace vtr::hyperv::testing {

inline bool virtual_loop::poll() {
  bool any = false;
  while (!events_.empty() && events_.begin()->first <= now_) {
    const auto event = std::move(events_.begin()->second);
    events_.erase(events_.begin());
    event();
    any = true;
  }
  return any;
}

inline void vmbus_host::rescind(host_device& device) {
  std::erase(devices_, &device);
  std::erase(waiting_, &device);
  host_channel* const channel = channel_of(device);
  if (channel == nullptr || version == 0) // or all of them are being forgotten, unsaid
    return;
  channel->revoked = true;
  say_numbers(channel_message_type::rescind, {channel->relid});
  if (closes_after.ns == 0)
    let_go(*channel);
  else
    loop_->after(closes_after, [this, relid = channel->relid, serial = channel->serial] {
      const auto found = channels_.find(relid);
      if (found == channels_.end() || found->second.serial != serial)
        return;
      if (found->second.open) {
        const auto bytes = static_cast<std::uint32_t>(ring_bytes(found->second, true));
        for (std::uint32_t at = 0; at < bytes; ++at)
          *ring_byte(found->second, true, at) = std::byte{0xee};
        ++late_writes;
      }
      let_go(found->second);
    });
}

inline std::uint64_t vmbus_host::call(std::uint64_t control, std::uint64_t input,
                                      std::uint64_t) noexcept {
  if (take_call && take_call(control, input))
    return 0;
  if ((control & 0xffff) == 0x5d)
    return signal(static_cast<std::uint32_t>(input), static_cast<std::uint32_t>(input >> 32));
  if (control != 0x5c)
    return 0x02;
  // As Hyper-V, which looks at all of the input, whatever the payload's size.
  if (input % 8 != 0 || input % 4096 > 4096 - 256)
    return 0x04;
  const auto* const bytes = reinterpret_cast<const std::byte*>(input);
  std::uint32_t head[4];
  std::memcpy(head, bytes, sizeof head);
  if (head[3] > 240)
    return 0x05;
  return post(head[0], head[2], {bytes + 16, head[3]});
}

inline bool vmbus_host::send(host_channel& channel, std::uint16_t type, std::uint16_t flags,
                             std::uint64_t transaction, std::span<const std::byte> descriptor,
                             std::span<const std::byte> payload) {
  std::vector<std::byte> packet(16 + descriptor.size() + payload.size());
  packet.resize((packet.size() + 7) & ~std::size_t{7});
  const std::uint16_t head[4] = {type, static_cast<std::uint16_t>((16 + descriptor.size()) / 8),
                                 static_cast<std::uint16_t>(packet.size() / 8), flags};
  std::memcpy(packet.data(), head, 8);
  std::memcpy(packet.data() + 8, &transaction, 8);
  if (!descriptor.empty())
    std::memcpy(packet.data() + 16, descriptor.data(), descriptor.size());
  if (!payload.empty())
    std::memcpy(packet.data() + 16 + descriptor.size(), payload.data(), payload.size());
  return send_raw(channel, packet);
}

inline bool vmbus_host::send_raw(host_channel& channel, std::span<const std::byte> packet) {
  const std::size_t size = ring_bytes(channel, true), total = packet.size() + 8;
  const std::uint32_t read = index(channel, true, 1);
  const std::size_t used = (channel.host_write + size - read) % size;
  if (total >= size - used) {
    channel.wanted_space = total;
    set_index(channel, true, 3, static_cast<std::uint32_t>(total));
    return false;
  }
  const std::uint32_t start = channel.host_write;
  std::uint32_t at = start;
  const auto put = [&](std::span<const std::byte> bytes) {
    for (const std::byte b : bytes) {
      *ring_byte(channel, true, at) = b;
      at = (at + 1) % static_cast<std::uint32_t>(size);
    }
  };
  put(packet);
  const std::uint32_t trailer[2] = {0, start};
  put(std::as_bytes(std::span(trailer)));
  channel.host_write = at;
  set_index(channel, true, 0, at);
  // Looked at again: the guest may have read all there was meanwhile, and sleep.
  if (index(channel, true, 2) == 0 && index(channel, true, 1) == start)
    interrupt(channel);
  return true;
}

inline std::optional<host_packet> vmbus_host::receive(host_channel& channel) {
  const auto size = static_cast<std::uint32_t>(ring_bytes(channel, false));
  const std::uint32_t written = index(channel, false, 0);
  if (written >= size || written % 8 != 0) {
    violations.emplace_back("write index out of range");
    return std::nullopt;
  }
  const std::uint32_t available = (written + size - channel.guest_read) % size;
  if (available == 0)
    return std::nullopt;
  const std::uint32_t start = channel.guest_read;
  const auto get = [&](std::uint32_t from, std::size_t n) {
    std::vector<std::byte> out(n);
    for (std::size_t i = 0; i < n; ++i)
      out[i] = *ring_byte(channel, false, static_cast<std::uint32_t>((start + from + i) % size));
    return out;
  };
  const auto raw = get(0, 16);
  std::uint16_t head[4];
  std::memcpy(head, raw.data(), 8);
  const std::uint32_t length = head[2] * 8u, data_at = head[1] * 8u;
  if (data_at < 16 || length < data_at || length + 8 > available) {
    violations.emplace_back("malformed packet");
    return std::nullopt;
  }
  std::uint32_t trailer[2];
  std::memcpy(trailer, get(length, 8).data(), 8);
  if (trailer[0] != 0 || trailer[1] != start)
    violations.emplace_back("wrong packet trailer");
  host_packet out{.type = head[0], .flags = head[3]};
  std::memcpy(&out.transaction, raw.data() + 8, 8);
  out.descriptor = get(16, data_at - 16);
  out.payload = get(data_at, length - data_at);
  channel.guest_read = (start + length + 8) % size;
  set_index(channel, false, 1, channel.guest_read);
  const std::uint32_t wanted = index(channel, false, 3);
  // Free space after and before, as this host counts it: all but what is used. The guest may
  // have written more before it asked.
  const std::uint32_t now = index(channel, false, 0) % size;
  const std::uint32_t after = size - (now + size - channel.guest_read) % size;
  const std::uint32_t before = after - std::min(after, length + 8);
  if (wanted != 0 && before < wanted && after >= wanted)
    interrupt(channel);
  return out;
}

inline void vmbus_host::let_go(host_channel& channel) {
  channel.gone = true;
  if (channel.open)
    close(channel);
  std::erase_if(gpadls_, [this, &channel](const auto& each) {
    if (each.second.relid != channel.relid || !each.second.complete())
      return false; // the rest of one the guest is still naming the pages of may come
    dropped_gpadls_.insert(each.first);
    if (each.second.torn_down)
      give_back(each.second.loan);
    return true;
  });
}

inline void vmbus_host::offer(host_device& device) {
  if (channel_of(device) != nullptr) { // the guest has not released the last one
    waiting_.push_back(&device);
    return;
  }
  host_channel channel;
  channel.device = &device;
  channel.serial = ++offers_made_;
  channel.relid = 1;
  while (channels_.contains(channel.relid))
    ++channel.relid;
  channel.connection = 0x1000 + channel.relid;
  std::vector<std::byte> bytes(196);
  const auto put = [&](std::size_t at, const auto& value) {
    std::memcpy(bytes.data() + at, &value, sizeof value);
  };
  put(0, channel_message_type::offer);
  put(8, device.type.bytes);
  put(24, device.instance.bytes);
  put(180, device.subchannel);
  put(184, channel.relid);
  put(192, channel.connection);
  channels_[channel.relid] = channel;
  say(bytes);
}

inline std::uint64_t vmbus_host::post(std::uint32_t connection, std::uint32_t message_type,
                                      std::span<const std::byte> payload) {
  if (++posts > busy_after)
    return 0x13;
  if (busy_posts > 0) {
    --busy_posts;
    return 0x13;
  }
  if (payload.size() < 8 || message_type != 1) {
    violations.emplace_back("not a channel message");
    return 0;
  }
  std::uint32_t type = 0;
  std::memcpy(&type, payload.data(), 4);
  const auto kind = static_cast<channel_message_type>(type);
  if (absent || (connection == 4 && !has_contact_connection))
    return 0x12;
  if (unknown_connection_posts > 0 && kind != channel_message_type::initiate_contact) {
    --unknown_connection_posts;
    return 0x12;
  }
  if (failing.contains(kind))
    return post_failure;
  heard.push_back(kind);
  if (kind == channel_message_type::initiate_contact) {
    contact(connection, payload);
    return 0;
  }
  if (version == 0) {
    // A guest that waited in vain for the answer to its contact may say that it leaves. OpenVMM
    // does not hear that before it has answered.
    if (contact_answered_ || kind != channel_message_type::unload)
      violations.emplace_back("a message before contact");
    return 0;
  }
  const bool leaves_unanswered = !contact_answered_ && kind == channel_message_type::unload;
  if (connection != (version >= 0x50000 ? message_connection : 1) &&
      !(leaves_unanswered && connection == 4))
    violations.emplace_back("a message on the wrong connection");
  take(kind, payload);
  return 0;
}

inline void vmbus_host::contact(std::uint32_t connection, std::span<const std::byte> payload) {
  if (payload.size() < 40)
    violations.emplace_back("a short contact");
  const std::uint32_t proposed = word(payload, 8);
  if (connection != (proposed >= 0x50000 ? 4u : 1u))
    violations.emplace_back("a contact on the wrong connection");
  if (proposed >= 0x50000 && std::to_integer<unsigned>(payload[16]) != 2)
    violations.emplace_back("a contact without its interrupt source");
  forget();
  contact_vp = word(payload, 12);
  const bool supported = versions.contains(proposed);
  std::vector<std::uint32_t> reply = {15, 0,
                                      (supported ? 1u : 0u) | std::uint32_t{contact_state} << 8};
  if (proposed >= 0x50000)
    reply.push_back(message_connection);
  if (supported && proposed >= 0x60000)
    reply.push_back(0); // features
  connecting_ = supported && contact_state == 0 ? proposed : 0;
  contact_answered_ = false;
  if (mute.contains(channel_message_type::initiate_contact)) // connected, and nobody is told
    version = std::exchange(connecting_, 0);
  answer(channel_message_type::initiate_contact, [this, reply, loans = loans_] {
    give_back_to(loans);
    if (connecting_ != 0) // not when it is said twice
      version = std::exchange(connecting_, 0);
    contact_answered_ = true;
    say(std::as_bytes(std::span(reply)));
  });
}

inline void vmbus_host::forget() {
  version = 0; // a device whose channel closes can tell that every one does
  for (auto& [relid, channel] : channels_)
    if (channel.open && channel.device->on_close)
      channel.device->on_close(*this, channel);
  // Its device was the last to use such memory, and the guest has the answer to the teardown.
  for (const auto& [id, gpadl] : gpadls_)
    if (gpadl.torn_down)
      give_back(gpadl.loan);
  channels_.clear();
  gpadls_.clear();
  dropped_gpadls_.clear();
  waiting_.clear();
  offered_ = false;
}

inline void vmbus_host::take(channel_message_type kind, std::span<const std::byte> payload) {
  const std::uint32_t first = word(payload, 8);
  switch (kind) {
  case channel_message_type::request_offers:
    answer(kind, [this] {
      offered_ = true;
      for (host_device* device : devices_)
        offer(*device);
      say_numbers(channel_message_type::offers_delivered, {});
    });
    break;
  case channel_message_type::unload:
    forget();
    answer(kind, [this, loans = loans_] {
      give_back_to(loans);
      say_numbers(channel_message_type::unload_response, {});
    });
    break;
  case channel_message_type::gpadl_header:
    gpadl_header(payload);
    break;
  case channel_message_type::gpadl_body:
    gpadl_body(payload);
    break;
  case channel_message_type::gpadl_teardown:
    teardown(first, word(payload, 12));
    break;
  case channel_message_type::open:
    open(payload);
    break;
  case channel_message_type::close:
    if (host_channel* const channel = known(first, "a close"); channel && !channel->revoked)
      close(*channel); // a withdrawn channel's device closes in its own time
    break;
  case channel_message_type::relid_released:
    if (host_channel* const channel = known(first, "a release")) {
      // Of a host that answers nothing the guest cannot know whether the device is done.
      if ((channel->open && answers_rescinded) || !channel->revoked)
        violations.emplace_back("a release of a channel in use");
      for (const auto& [id, gpadl] : gpadls_)
        if (gpadl.relid == first && answers_rescinded)
          violations.emplace_back("a release before the device let go of the memory");
      host_device* const device = channel->device;
      channels_.erase(first);
      if (std::erase(waiting_, device) != 0)
        offer(*device);
    }
    break;
  default:
    violations.emplace_back("an unknown message");
  }
}

inline void vmbus_host::lend(host_gpadl& gpadl, std::byte* page) {
  const auto [had, fresh] = lent_.try_emplace(page, lent_page{gpadl.id, gpadl.loan});
  if (!fresh && had->second.loan != gpadl.loan && !std::exchange(gpadl.lent_twice, true))
    violations.emplace_back("lent memory the host has");
}

inline void vmbus_host::add_pages(host_gpadl& gpadl, std::span<const std::byte> numbers) {
  for (std::size_t at = 0; at + 8 <= numbers.size() && !gpadl.complete(); at += 8) {
    std::uint64_t number = 0;
    std::memcpy(&number, numbers.data() + at, 8);
    auto* const page = reinterpret_cast<std::byte*>(number * 4096);
    lend(gpadl, page);
    gpadl.pages.push_back(page);
  }
  if (!gpadl.complete())
    return;
  const std::uint32_t relid = gpadl.relid, id = gpadl.id;
  const std::uint64_t loan = gpadl.loan;
  const bool refused = refuse_gpadls > 0;
  if (refused) {
    --refuse_gpadls;
    gpadls_.erase(id);
  }
  answer(
      channel_message_type::gpadl_header,
      [this, relid, id, loan, refused] {
        if (silent(relid))
          return;
        if (refused)
          give_back(loan);
        say_numbers(channel_message_type::gpadl_created, {relid, id, refused ? 0xc0000001 : 0});
      },
      relid);
}

inline void vmbus_host::gpadl_header(std::span<const std::byte> payload) {
  host_gpadl gpadl{.relid = word(payload, 8), .id = word(payload, 12), .loan = ++loans_};
  const host_channel* const channel = known(gpadl.relid, "a GPADL");
  if (channel == nullptr)
    return;
  const std::uint32_t lengths = word(payload, 16);
  gpadl.expected = ((lengths & 0xffff) - 8) / 8;
  if (gpadl.id == 0 || gpadls_.contains(gpadl.id) || lengths >> 16 != 1 ||
      word(payload, 20) != gpadl.expected * 4096 || word(payload, 24) != 0) {
    violations.emplace_back("a malformed GPADL");
    return;
  }
  add_pages(gpadls_[gpadl.id] = gpadl, payload.subspan(28));
  const auto found = gpadls_.find(gpadl.id); // not there if it was refused
  if (channel->gone && found != gpadls_.end() && found->second.complete()) {
    gpadls_.erase(found); // posted before the guest heard of the rescind
    dropped_gpadls_.insert(gpadl.id);
  }
}

inline void vmbus_host::gpadl_body(std::span<const std::byte> payload) {
  if (dropped_gpadls_.contains(word(payload, 12)))
    return; // posted before the guest heard of the rescind
  const auto found = gpadls_.find(word(payload, 12));
  if (found == gpadls_.end() || found->second.complete() ||
      word(payload, 8) != ++found->second.bodies) {
    violations.emplace_back("a GPADL body out of place");
    return;
  }
  add_pages(found->second, payload.subspan(16));
}

inline void vmbus_host::teardown(std::uint32_t relid, std::uint32_t id) {
  host_channel* const channel = known(relid, "a teardown");
  const auto found = gpadls_.find(id);
  const bool dropped = dropped_gpadls_.contains(id); // by a rescind not yet heard of
  if (!dropped && (channel == nullptr || found == gpadls_.end() || !found->second.complete())) {
    violations.emplace_back("a teardown of an unknown GPADL");
    return;
  }
  if (channel != nullptr && channel->open && channel->gpadl == id && !channel->revoked)
    violations.emplace_back("a teardown of an open channel's rings");
  // The host uses the memory up to the moment it answers, and of a withdrawn channel until its
  // device lets go, which the answer does not wait for.
  std::uint64_t loan = 0; // the id's last
  for (const auto& [page, lent] : lent_)
    if (lent.gpadl == id)
      loan = std::max(loan, lent.loan);
  answer(
      channel_message_type::gpadl_teardown,
      [this, relid, id, loan] {
        if (silent(relid))
          return;
        const auto withdrawn = channels_.find(relid);
        const bool writing =
            withdrawn != channels_.end() && withdrawn->second.revoked && !withdrawn->second.gone;
        if (const auto used = gpadls_.find(id); writing && used != gpadls_.end())
          used->second.torn_down = true;
        else
          give_back(loan);
        if (!writing && gpadls_.erase(id) != 0)
          for (auto& [other, each] : channels_)
            if (other == relid && each.gpadl == id)
              each.open = false;
        say_numbers(channel_message_type::gpadl_torndown, {id});
      },
      relid);
}

inline void vmbus_host::open(std::span<const std::byte> payload) {
  const std::uint32_t relid = word(payload, 8), id = word(payload, 12), gpadl = word(payload, 16);
  host_channel* const channel = known(relid, "an open");
  if (channel == nullptr || channel->revoked)
    return; // no answer
  const auto rings = gpadls_.find(gpadl);
  const std::uint32_t in_page = word(payload, 24);
  if (payload.size() != 148 || channel->open || rings == gpadls_.end() ||
      !rings->second.complete() || in_page < 2 || in_page + 2 > rings->second.pages.size()) {
    violations.emplace_back("a malformed open");
    return;
  }
  const bool refused = channel->device->refuse_open;
  // The channel opens when the answer is sent, so a mute host never opened it.
  answer(
      channel_message_type::open,
      [this, relid, id, gpadl, in_page, refused, serial = channel->serial, vp = word(payload, 20),
       user = std::vector(payload.begin() + 28, payload.end())] {
        const auto found = channels_.find(relid);
        // A withdrawn channel's OPEN is not answered, nor in the name of the relid's next one.
        if (found == channels_.end() || found->second.revoked || found->second.serial != serial)
          return;
        host_channel& opened = found->second;
        const bool again = std::exchange(opened.last_open, id) == id; // it is said twice
        if (!refused && !again) {
          opened.open = true;
          opened.gpadl = gpadl;
          opened.in_page = in_page;
          opened.target_vp = vp;
          opened.user = user;
          opened.guest_read = opened.host_write = 0;
          opened.wanted_space = 0;
        }
        say_numbers(channel_message_type::open_result, {relid, id, refused ? 0xc0000001 : 0});
        if (opened.open && !again && opened.device->on_open)
          opened.device->on_open(*this, opened);
      },
      relid);
}

inline std::uint64_t vmbus_host::signal(std::uint32_t connection, std::uint32_t flag) {
  if (refuse_signals > 0) {
    --refuse_signals;
    return 0x12; // an invalid connection
  }
  for (auto& [relid, channel] : channels_)
    if (channel.connection == connection && flag == 0) {
      ++channel.signals;
      if (!channel.open)
        return 0;
      const bool space = channel.wanted_space != 0;
      channel.wanted_space = 0;
      if (space) {
        set_index(channel, true, 3, 0);
        if (channel.device->on_space)
          channel.device->on_space(*this, channel);
      }
      if (!space && index(channel, false, 0) == channel.guest_read)
        ++channel.idle_signals;
      if (!channel.paused)
        serve(channel);
      return 0;
    }
  return 0x12;
}

inline vtr::lease guest_memory::take_block(std::size_t pages, std::optional<std::uint32_t> pool) {
  block_type& block = blocks_.emplace_back(this, std::vector<page>(pages), pool);
  const std::size_t bytes = pages * sizeof(page);
  ++out;
  return {block.pages[0].bytes, static_cast<std::uint32_t>(bytes),
          [](void* context, std::byte*) noexcept {
            const block_type& of = *static_cast<block_type*>(context);
            of.owner->released(of);
          },
          &block};
}

inline void guest_memory::released(const block_type& block) {
  --out;
  const std::span<const std::byte> memory = std::as_bytes(std::span(block.pages));
  if (host_->holds(memory.data(), memory.size()))
    host_->violations.emplace_back("released memory the host has");
  if (read_by_device && read_by_device(memory))
    host_->violations.emplace_back("released memory of a packet that is not completed");
  for (const auto& [by, used] : used_)
    if (std::less<>{}(used.data(), memory.data() + memory.size()) &&
        std::less<>{}(memory.data(), used.data() + used.size()))
      host_->violations.emplace_back("released memory that core " + std::to_string(by) +
                                     " still has");
  if (block.pool && *block.pool != core)
    host_->violations.emplace_back("released on another core than its pool's");
}

} // namespace vtr::hyperv::testing

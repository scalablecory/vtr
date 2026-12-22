// A simulated VMBus host, for host tests of the bus and of the devices on it: a
// hypercall_port on one side, the SynIC pages of hypervisor_model.hpp on the other, in
// virtual time (`virtual_loop`).
//
// Models (the sources are in decision 0200): connection ids and version negotiation from 4.0
// to 6.0, the 5.0 change of connection included; offers, rescinds and releases (a relid is
// used again, and a withdrawn device offered again, once the guest has released it); GPADLs in
// several messages; opening and closing; unload, and a contact on a bus in use; both rings of
// an open channel, read and written through the GPADL's page list, with the signals each
// side owes the other. A device is a `host_device`: what it does with a packet is a function.
// What a guest must not do is recorded in `violations`, among it releasing memory the host
// still has (guest_memory reports that).
// Faults: a message type left unanswered, answered twice or answered late; no buffers for a
// number of posts; refusals; and `say`, which sends the guest any bytes. A withdrawn channel's
// requests are answered as OpenVMM does or not at all (`answers_rescinded`), and its device
// stops using the shared memory at the rescind or, as OpenVMM's, later (`closes_after`).
// Does not model: monitor pages, subchannel requests, moving a channel to another processor,
// protocol 6.0's optional features, the throttling of a guest that signals too much.
#pragma once

#include "hypervisor_model.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/vmbus_message.hpp>
#include <vtr/hyperv/vmbus_ring.hpp>
#include <vtr/time/time.hpp>

namespace model {

using vtr::hyperv::channel_message_type;
using vtr::hyperv::guid;

// Virtual time: a clock, and the event source a loop sleeps on. Sleeping moves the clock to
// the next event or the deadline. Sleeping with neither is a guest that waits for good: it
// panics.
class virtual_loop {
public:
  [[nodiscard]] vtr::time::instant now() const noexcept { return now_; }
  void after(vtr::time::duration delay, std::function<void()> event) {
    events_.emplace(now_ + delay, std::move(event));
  }
  bool poll() {
    bool any = false;
    while (!events_.empty() && events_.begin()->first <= now_) {
      const auto event = std::move(events_.begin()->second);
      events_.erase(events_.begin());
      event();
      any = true;
    }
    return any;
  }
  void wait(vtr::time::instant deadline) {
    ++sleeps;
    const auto next = events_.empty() ? deadline : std::min(deadline, events_.begin()->first);
    if (next == vtr::time::instant::max())
      vtr::panic("virtual_loop: nothing will ever happen");
    now_ = std::max(now_, next);
  }
  std::uint64_t sleeps = 0;

private:
  vtr::time::instant now_{1'000'000'000};
  std::multimap<vtr::time::instant, std::function<void()>> events_;
};

class vmbus_host;
struct host_channel;

// A packet as the host reads it from a guest's ring.
struct host_packet {
  std::uint16_t type = 0, flags = 0;
  std::uint64_t transaction = 0;
  std::vector<std::byte> descriptor = {}, payload = {};
};

// A device the host offers.
struct host_device {
  guid type, instance;
  std::function<void(vmbus_host&, host_channel&, const host_packet&)> on_packet;
  // on_space: the guest made the room a refused send waits for.
  std::function<void(vmbus_host&, host_channel&)> on_open, on_close, on_space;
  bool refuse_open = false;
  std::uint16_t subchannel = 0;
};

struct host_gpadl {
  std::uint32_t relid = 0, id = 0;
  std::size_t expected = 0; // pages
  std::vector<std::byte*> pages = {};
  std::uint32_t bodies = 0;
  [[nodiscard]] bool complete() const { return pages.size() == expected; }
};

struct host_channel {
  host_device* device = nullptr;
  std::uint32_t relid = 0, connection = 0;
  std::uint64_t serial = 0; // of the offer: tells apart channels of one relid
  bool open = false, revoked = false;
  bool gone = false;   // revoked, and the device has let go of the memory
  bool paused = false; // the device reads nothing until vmbus_host::resume
  std::uint32_t gpadl = 0, in_page = 0;
  std::vector<std::byte> user;
  std::uint32_t target_vp = 0;
  std::uint32_t guest_read = 0, host_write = 0; // the host's own indices
  std::uint64_t signals = 0;                    // from the guest
  std::uint64_t idle_signals = 0;               // of them, that found nothing new
  std::uint64_t interrupts = 0;                 // to the guest
  std::uint64_t wanted_space = 0;               // the host waits to write this much
};

class vmbus_host {
public:
  vmbus_host(hypervisor& hv, virtual_loop& loop) : hv_(&hv), loop_(&loop) {}

  // --- what a test sets ----------------------------------------------------------------
  std::set<std::uint32_t> versions = {0x40000, 0x40001, 0x50000, 0x50001,
                                      0x50002, 0x50003, 0x60000};
  bool has_contact_connection = true;      // false as hosts before 5.0: connection 4 is unknown
  std::uint32_t message_connection = 0x51; // what 5.0 and later are told to use
  std::uint8_t contact_state = 0;
  bool absent = false;                          // no VMBus: every connection is unknown
  int busy_posts = 0;                           // this many more posts find no buffer
  std::uint64_t busy_after = ~std::uint64_t{0}; // and so does every one after this many
  int unknown_connection_posts = 0;             // this many more find no connection
  std::uint16_t post_failure = 0;               // the status of posts of `failing`
  std::set<channel_message_type> failing;
  std::set<channel_message_type> mute, twice; // by the type of the guest's message
  std::map<channel_message_type, vtr::time::duration> late;
  vtr::time::duration delay = vtr::time::microseconds(10); // of every answer
  int refuse_gpadls = 0;
  bool answers_rescinded = true; // teardowns and GPADLs of a withdrawn channel
  // From a rescind until the device lets go of the memory. When it does it writes to the ring
  // the guest reads, every byte of its data: a last packet, for all the guest knows.
  vtr::time::duration closes_after{0};

  // --- what a test reads ---------------------------------------------------------------
  std::vector<std::string> violations;
  std::vector<channel_message_type> heard;
  std::uint32_t version = 0; // agreed; 0: not connected
  std::uint32_t contact_vp = 0;
  std::uint64_t posts = 0; // every attempt, refused ones included
  int late_writes = 0;     // to the rings of a withdrawn channel

  [[nodiscard]] std::size_t count(channel_message_type type) const {
    return static_cast<std::size_t>(std::ranges::count(heard, type));
  }
  [[nodiscard]] bool holds(const std::byte* memory, std::size_t bytes) const {
    for (const auto& [id, gpadl] : gpadls_)
      for (const std::byte* page : gpadl.pages)
        if (page >= memory && page < memory + bytes)
          return true;
    return false;
  }
  [[nodiscard]] std::size_t gpadls() const { return gpadls_.size(); }
  // Byte `at` of memory the guest shared, or null; what follows it does up to the page's end.
  [[nodiscard]] std::byte* shared(std::uint32_t gpadl, std::size_t at) const {
    const auto found = gpadls_.find(gpadl);
    if (found == gpadls_.end() || !found->second.complete() ||
        at / 4096 >= found->second.pages.size())
      return nullptr;
    return found->second.pages[at / 4096] + at % 4096;
  }
  [[nodiscard]] std::size_t shared_bytes(std::uint32_t gpadl) const {
    const auto found = gpadls_.find(gpadl);
    return found == gpadls_.end() ? 0 : found->second.pages.size() * 4096;
  }
  host_channel* channel_of(const host_device& device) {
    for (auto& [relid, channel] : channels_)
      if (channel.device == &device)
        return &channel;
    return nullptr;
  }

  // --- the host's own actions ----------------------------------------------------------
  void add(host_device& device) {
    devices_.push_back(&device);
    if (version != 0 && offered_)
      offer(device);
  }
  // Withdraws a device's channel, now.
  void rescind(host_device& device) {
    std::erase(devices_, &device);
    host_channel* const channel = channel_of(device);
    if (channel == nullptr)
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
  // Any channel message, from raw bytes.
  void say(std::span<const std::byte> payload) {
    hv_->post(vtr::hyperv::vmbus_source, vtr::hyperv::vmbus_message_type, payload);
  }
  void say_numbers(channel_message_type type, std::vector<std::uint32_t> numbers) {
    std::vector<std::uint32_t> words = {static_cast<std::uint32_t>(type), 0};
    words.insert(words.end(), numbers.begin(), numbers.end());
    say(std::as_bytes(std::span(words)));
  }

  // The hypercall_port.
  std::uint64_t call(std::uint64_t control, std::uint64_t input, std::uint64_t) noexcept {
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

  // --- rings, the host's end -----------------------------------------------------------

  // Writes a packet to the guest. False if it does not fit: the host then waits for space.
  bool send(host_channel& channel, std::uint16_t type, std::uint16_t flags,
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
  // The same from the bytes of a packet without its trailer.
  bool send_raw(host_channel& channel, std::span<const std::byte> packet) {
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
    if (index(channel, true, 2) == 0 && read == start)
      interrupt(channel);
    return true;
  }
  // Reads the next packet the guest wrote.
  std::optional<host_packet> receive(host_channel& channel) {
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
    // Free space before and after, as this host counts it: all but what is used.
    const std::uint32_t before = size - available, after = before + length + 8;
    channel.guest_read = (start + length + 8) % size;
    set_index(channel, false, 1, channel.guest_read);
    const std::uint32_t wanted = index(channel, false, 3);
    if (wanted != 0 && before < wanted && after >= wanted)
      interrupt(channel);
    return out;
  }
  void interrupt(host_channel& channel) {
    ++channel.interrupts;
    hv_->set_event(vtr::hyperv::vmbus_source, channel.relid);
  }
  // Lets a paused device read what has come.
  void resume(host_channel& channel) {
    channel.paused = false;
    serve(channel);
  }
  // A field of a ring's header: 0 write index, 1 read index, 2 interrupt mask, 3 space wanted,
  // 16 features. `to_guest` is the ring the host writes.
  std::uint32_t index(host_channel& channel, bool to_guest, std::size_t field) {
    std::uint32_t value = 0;
    std::memcpy(&value, header(channel, to_guest) + 4 * field, 4);
    return value;
  }
  void set_index(host_channel& channel, bool to_guest, std::size_t field, std::uint32_t value) {
    std::memcpy(header(channel, to_guest) + 4 * field, &value, 4);
  }
  std::size_t ring_bytes(host_channel& channel, bool to_guest) {
    const std::size_t pages = gpadls_.at(channel.gpadl).pages.size();
    return 4096 * (to_guest ? pages - channel.in_page - 1 : channel.in_page - 1);
  }

private:
  std::byte* header(host_channel& channel, bool to_guest) {
    return gpadls_.at(channel.gpadl).pages[to_guest ? channel.in_page : 0];
  }
  std::byte* ring_byte(host_channel& channel, bool to_guest, std::uint32_t at) {
    const std::size_t page = (to_guest ? channel.in_page : 0) + 1 + at / 4096;
    return gpadls_.at(channel.gpadl).pages[page] + at % 4096;
  }

  // A withdrawn channel's device is done with everything the guest shared.
  void let_go(host_channel& channel) {
    channel.gone = true;
    if (channel.open)
      close(channel);
    std::erase_if(gpadls_, [this, &channel](const auto& each) {
      if (each.second.relid != channel.relid)
        return false;
      dropped_gpadls_.insert(each.first);
      return true;
    });
  }
  // Whether the guest may be told no more about this channel.
  bool silent(std::uint32_t relid) const {
    const auto found = channels_.find(relid);
    return !answers_rescinded && (found == channels_.end() || found->second.revoked);
  }

  void offer(host_device& device) {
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

  // Answers the guest's message of type `asked`, as the faults set for it say.
  void answer(channel_message_type asked, std::function<void()> what) {
    if (mute.contains(asked))
      return;
    const auto extra = late.find(asked);
    const auto when = extra == late.end() ? delay : extra->second;
    if (twice.contains(asked))
      loop_->after(when, what);
    loop_->after(when, std::move(what));
  }

  std::uint64_t post(std::uint32_t connection, std::uint32_t message_type,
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
      violations.emplace_back("a message before contact");
      return 0;
    }
    if (connection != (version >= 0x50000 ? message_connection : 1))
      violations.emplace_back("a message on the wrong connection");
    take(kind, payload);
    return 0;
  }

  static std::uint32_t word(std::span<const std::byte> payload, std::size_t at) {
    std::uint32_t value = 0;
    if (at + 4 <= payload.size())
      std::memcpy(&value, payload.data() + at, 4);
    return value;
  }

  void contact(std::uint32_t connection, std::span<const std::byte> payload) {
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
    if (supported && contact_state == 0)
      version = proposed;
    answer(channel_message_type::initiate_contact,
           [this, reply] { say(std::as_bytes(std::span(reply))); });
  }

  // As if the guest had never been: a contact or an unload.
  void forget() {
    for (auto& [relid, channel] : channels_)
      if (channel.open && channel.device->on_close)
        channel.device->on_close(*this, channel);
    channels_.clear();
    gpadls_.clear();
    dropped_gpadls_.clear();
    waiting_.clear();
    version = 0;
    offered_ = false;
  }

  void take(channel_message_type kind, std::span<const std::byte> payload) {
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
      answer(kind, [this] { say_numbers(channel_message_type::unload_response, {}); });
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
        if (channel->open || !channel->revoked)
          violations.emplace_back("a release of a channel in use");
        for (const auto& [id, gpadl] : gpadls_)
          if (gpadl.relid == first)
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

  host_channel* known(std::uint32_t relid, const char* what) {
    const auto found = channels_.find(relid);
    if (found != channels_.end())
      return &found->second;
    violations.push_back(std::string(what) + " of an unknown channel");
    return nullptr;
  }

  void add_pages(host_gpadl& gpadl, std::span<const std::byte> numbers) {
    for (std::size_t at = 0; at + 8 <= numbers.size() && !gpadl.complete(); at += 8) {
      std::uint64_t number = 0;
      std::memcpy(&number, numbers.data() + at, 8);
      gpadl.pages.push_back(reinterpret_cast<std::byte*>(number * 4096));
    }
    if (!gpadl.complete())
      return;
    const std::uint32_t relid = gpadl.relid, id = gpadl.id;
    const bool refused = refuse_gpadls > 0;
    if (refused) {
      --refuse_gpadls;
      gpadls_.erase(id);
    }
    answer(channel_message_type::gpadl_header, [this, relid, id, refused] {
      if (silent(relid))
        return;
      say_numbers(channel_message_type::gpadl_created, {relid, id, refused ? 0xc0000001 : 0});
    });
  }
  void gpadl_header(std::span<const std::byte> payload) {
    host_gpadl gpadl{.relid = word(payload, 8), .id = word(payload, 12)};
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
    if (channel->gone) { // posted before the guest heard of the rescind
      gpadls_.erase(gpadl.id);
      dropped_gpadls_.insert(gpadl.id);
    }
  }
  void gpadl_body(std::span<const std::byte> payload) {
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
  void teardown(std::uint32_t relid, std::uint32_t id) {
    host_channel* const channel = known(relid, "a teardown");
    const auto found = gpadls_.find(id);
    const bool dropped = dropped_gpadls_.contains(id); // by a rescind not yet heard of
    if (!dropped && (channel == nullptr || found == gpadls_.end() || !found->second.complete())) {
      violations.emplace_back("a teardown of an unknown GPADL");
      return;
    }
    if (channel != nullptr && channel->open && channel->gpadl == id && !channel->revoked)
      violations.emplace_back("a teardown of an open channel's rings");
    // The host uses the memory up to the moment it answers.
    answer(channel_message_type::gpadl_teardown, [this, relid, id] {
      if (silent(relid))
        return;
      if (gpadls_.erase(id) != 0)
        for (auto& [other, each] : channels_)
          if (other == relid && each.gpadl == id)
            each.open = false;
      say_numbers(channel_message_type::gpadl_torndown, {id});
    });
  }

  void open(std::span<const std::byte> payload) {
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
    answer(channel_message_type::open,
           [this, relid, id, gpadl, in_page, refused, vp = word(payload, 20),
            user = std::vector(payload.begin() + 28, payload.end())] {
             const auto found = channels_.find(relid);
             if (found == channels_.end() || found->second.revoked)
               return; // a withdrawn channel's OPEN is not answered
             host_channel& opened = found->second;
             if (!refused && !opened.open) {
               opened.open = true;
               opened.gpadl = gpadl;
               opened.in_page = in_page;
               opened.target_vp = vp;
               opened.user = user;
               opened.guest_read = opened.host_write = 0;
               opened.wanted_space = 0;
             }
             say_numbers(channel_message_type::open_result, {relid, id, refused ? 0xc0000001 : 0});
             if (opened.open && opened.device->on_open)
               opened.device->on_open(*this, opened);
           });
  }
  void close(host_channel& channel) {
    if (!channel.open)
      violations.emplace_back("a close of a closed channel");
    if (channel.open && channel.device->on_close)
      channel.device->on_close(*this, channel);
    channel.open = false;
  }

  std::uint64_t signal(std::uint32_t connection, std::uint32_t flag) {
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
  void serve(host_channel& channel) {
    while (channel.open && !channel.paused) {
      const auto packet = receive(channel);
      if (!packet)
        return;
      if (channel.device->on_packet)
        channel.device->on_packet(*this, channel, *packet);
    }
  }

  hypervisor* hv_;
  virtual_loop* loop_;
  std::vector<host_device*> devices_;
  std::map<std::uint32_t, host_channel> channels_;
  std::map<std::uint32_t, host_gpadl> gpadls_;
  std::set<std::uint32_t> dropped_gpadls_; // let go of at a rescind, without a teardown
  std::vector<host_device*> waiting_;      // to be offered when their last channel is released
  std::uint64_t offers_made_ = 0;
  bool offered_ = false;
};
static_assert(vtr::hyperv::hypercall_port<vmbus_host>);

// Page-aligned memory for a guest to share, as leases. Releasing one the host still has is a
// violation, and the storage itself is freed only with this object.
class guest_memory {
public:
  explicit guest_memory(vmbus_host& host) : host_(&host) {}
  vtr::lease take(std::size_t pages) {
    auto& block = blocks_.emplace_back(std::make_unique<block_t>());
    block->owner = this;
    block->pages = std::make_unique<vtr::hyperv::page[]>(pages);
    block->bytes = pages * 4096;
    ++out;
    return {block->pages[0].bytes, static_cast<std::uint32_t>(block->bytes),
            [](void* context, std::byte* storage) noexcept {
              const block_t& released = *static_cast<block_t*>(context);
              --released.owner->out;
              if (released.owner->host_->holds(storage, released.bytes))
                released.owner->host_->violations.emplace_back("released memory the host has");
            },
            block.get()};
  }
  int out = 0; // leases not released

private:
  struct block_t {
    guest_memory* owner = nullptr;
    std::unique_ptr<vtr::hyperv::page[]> pages;
    std::size_t bytes = 0;
  };
  vmbus_host* host_;
  std::vector<std::unique_ptr<block_t>> blocks_;
};

} // namespace model

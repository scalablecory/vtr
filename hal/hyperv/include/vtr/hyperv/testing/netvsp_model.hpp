// A simulated virtual switch port, on the simulated VMBus host (vmbus_host.hpp): NVSP and RNDIS
// as a host speaks them, for tests of the network driver. The sources are in decision 0202.
//
// Models: version negotiation; the order of the set-up messages, which OpenVMM enforces; the
// shared receive buffer and its sections, a section being the host's until it lends it and
// again once the guest completes the packet; frames both ways, tags beside them; control
// requests, one at a time; the packet filter; the farewell.
// Several channels (decision 0292): the guest asks for further ones, which the host offers under
// the adapter's instance and withdraws when the first one closes; frames are spread over them by
// the guest's table (switch_spread.hpp), and a channel's packets are completed on it. After each
// table the host says where it would like the guest to send. As the one real Hyper-V that was
// asked; that the offers come after the answer, and that table before its own, are assumptions.
// Where hosts differ, a member picks: how a version is refused, whether lengths are exact or
// the whole section's, where the frame lies in its message, how many messages share a range
// and how many ranges a packet, where an indication's buffer is.
// Faults: a request or message left unanswered, an RNDIS one also answered late or twice; sends
// held back; answers edited before they go; a link that loses, repeats, reorders or damages
// frames; channels refused, too few, late, promised and never offered, not opened, taken away, or
// still offered when the first closed; a table that is refused or not obeyed.
// What a guest must not do is recorded in the host's `violations`, among it changing a frame
// the host has not completed, and closing the first channel before the others.
// Does not model: send buffers, offloads, accelerated networking.
#pragma once

#include "switch_spread.hpp"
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

namespace vtr::hyperv::testing {

using frame_bytes = std::vector<std::byte>;
using words = std::vector<std::uint32_t>;

// The switch port. Its `device` is what a test offers on the host, which must outlive it.
class netvsp {
public:
  explicit netvsp(vmbus_host& host);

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
  std::set<std::uint32_t> mute_nvsp; // by the type of the guest's message
  // By the type of the guest's message, or by the object that it is about: not taken at all;
  // answered that much later; answered twice. A late answer dies with the first channel.
  std::set<std::uint32_t> mute_rndis;
  std::map<std::uint32_t, vtr::time::duration> late_rndis;
  std::set<std::uint32_t> twice_rndis;
  std::map<std::uint32_t, std::uint32_t> rndis_status; // by object; 2: INITIALIZE, 8: KEEPALIVE
  std::function<void(words&)> edit;                    // every NVSP answer and RNDIS reply
  std::uint32_t send_status = 1;                       // of the completions of what the guest sends
  bool hold_sends = false;                             // completes none until release_sends
  bool keep_control = false; // answers control messages, but never completes their packets
  bool ignore_filter = false;
  unsigned lose_every = 0, repeat_every = 0, damage_every = 0, swap_every = 0; // frames, 0: none

  // --- several channels, numbered from 0, which is `device` ------------------------------
  switch_spread spread;                       // how frames are spread, with faults of its own
  std::uint32_t most_further = 7;             // channels that it gives beside the first
  std::uint32_t channels_status = 1;          // of the answer to the request; not 1: refused
  std::optional<std::uint32_t> says_it_gives; // in that answer, whatever it offers
  vtr::time::duration channels_answered_after{0};
  std::map<std::uint32_t, vtr::time::duration> offered_after; // by channel, from the answer on
  std::set<std::uint32_t> never_offered;
  // Of the receive buffer's parts each channel has its own share, as with OpenVMM.
  bool divides_buffer = false;
  bool zeros_first = false;     // a table of nothing before each for sending
  bool mute_send_table = false; // sends none of its own accord
  // Still offers the further channels after the first one closed, and offers none anew to a guest
  // that asks again. Not once the adapter is taken away or the guest leaves the bus.
  bool keeps_further = false;
  // Channel `number`, 1 or more, for its refuse_open and mute. It is offered when the guest asks
  // for channels, and not before.
  host_device& further(std::uint32_t number);

  // --- what a test reads ---------------------------------------------------------------
  std::deque<frame_bytes> sent;           // by the guest, tags in place
  std::vector<std::uint32_t> sent_on;     // the channel of each frame ever sent, in that order
  std::vector<std::uint32_t> asked_for;   // how many channels, by each request
  std::uint64_t no_channel = 0;           // frames lost, as their channel was not open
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
  // Whether a part of `memory` is of a packet that the guest sent and that is not completed.
  [[nodiscard]] bool reads(std::span<const std::byte> memory) const {
    return std::ranges::any_of(held_, [memory](const send_type& each) {
      return std::ranges::any_of(each.memory, [memory](const part& piece) {
        return std::less<>{}(piece.from, memory.data() + memory.size()) &&
               std::less<>{}(memory.data(), piece.from + piece.bytes);
      });
    });
  }
  host_channel* channel(std::uint32_t number = 0) {
    if (number == 0)
      return host_->channel_of(device);
    return number <= further_.size() ? host_->channel_of(further_[number - 1]) : nullptr;
  }

  // --- what a test does ----------------------------------------------------------------
  // Frames that come together, in one packet if the host does that.
  void arrive(std::vector<frame_bytes> frames);
  void arrive(frame_bytes frame) {
    std::vector<frame_bytes> one;
    one.push_back(std::move(frame));
    arrive(std::move(one));
  }
  // A control message of the host's own.
  void say_rndis(const words& message, std::size_t outside = 0);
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
                std::optional<std::uint32_t> count = std::nullopt, std::uint32_t number = 0);
  // Any packet of the host's, on channel `number`, its payload as long as the version's messages.
  void say(std::uint16_t type, std::uint16_t flags, std::uint64_t id, const words& descriptor,
           words payload, std::uint32_t number = 0) {
    payload.resize(version == 0x60001 ? 10 : 8);
    say_whole(type, flags, id, descriptor, payload, number);
  }
  void say_whole(std::uint16_t type, std::uint16_t flags, std::uint64_t id, const words& descriptor,
                 const words& payload, std::uint32_t number = 0) {
    outbox_[number].push_back([=, this](host_channel& to) {
      return host_->send(to, type, flags, id, std::as_bytes(std::span(descriptor)),
                         std::as_bytes(std::span(payload)));
    });
    flush(number);
  }
  // Where the host would like the guest to send: a channel for each entry. At any time.
  void say_send_table(const words& table);
  // Withdraws channel `number` alone, or the whole adapter, its further channels first.
  void take_away(std::uint32_t number);
  void take_all_away();
  // Completes the sends held back, or the first `count`.
  void release_sends(std::size_t count = ~std::size_t{0}) {
    while (count-- != 0 && !held_.empty()) {
      const send_type done = std::move(held_.front());
      held_.pop_front();
      if (gather(done.memory) != done.copy)
        host_->violations.emplace_back("a frame changed before it was completed");
      say(11, 0, done.id, {}, {108, send_status}, done.channel);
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
    std::uint32_t channel = 0;
  };
  // Frames or an answer on their way to the guest, in parts of the receive buffer.
  struct transfer_type {
    std::uint32_t channel = 0;
    std::vector<std::size_t> sections;
  };

  void violation(const char* what) { host_->violations.emplace_back(what); }

  // The functions of host_device, for channel `number`.
  void serve(host_device& of, std::uint32_t number);
  // The first channel opens or closes: the guest is a new one.
  void forget();
  // What was on its way on one channel is not any more.
  void forget_channel(std::uint32_t number);
  void flush(std::uint32_t number) {
    host_channel* const to = channel(number);
    std::deque<std::function<bool(host_channel&)>>& waiting = outbox_[number];
    while (to != nullptr && to->open && !waiting.empty() && waiting.front()(*to))
      waiting.pop_front();
  }

  // The first channel closes: the others go too.
  void withdraw_further();
  void ask_channels(std::uint64_t id, const words& message, bool answered);
  void offer_further(std::uint32_t number);
  // Now, or after `delay` if the guest is still the same.
  void later(vtr::time::duration delay, std::function<void()> what);
  void capabilities_asked(std::uint32_t id, const words& message, std::span<const std::byte> bytes);
  // Takes a table for receiving: the status of its answer.
  std::uint32_t take_table(std::span<const std::byte> value);
  void reply(words message);

  std::vector<frame_bytes> through_link(std::vector<frame_bytes> frames);

  // A frame as an RNDIS message, its tag beside it.
  std::vector<std::byte> packet_message(const frame_bytes& frame) const;

  // A part of the receive buffer with these bytes, for channel `number`.
  std::optional<std::size_t> lend(std::span<const std::byte> bytes, std::uint32_t number);
  // Frames that are all for one channel.
  void arrive_on(std::uint32_t number, const std::vector<frame_bytes>& frames);

  void take(const host_packet& packet, std::uint32_t number);

  void answer(std::uint64_t id, words message) {
    if (edit)
      edit(message);
    say(11, 0, id, {}, std::move(message));
  }

  // Any order but this ends the channel on OpenVMM.
  void nvsp(std::uint64_t id, const words& message, bool answered);

  // The memory a packet's descriptor lists.
  std::vector<std::vector<part>> ranges_of(const host_packet& packet);
  static std::vector<std::byte> gather(const std::vector<part>& parts) {
    std::vector<std::byte> out;
    for (const part& each : parts)
      out.insert(out.end(), each.from, each.from + each.bytes);
    return out;
  }

  void rndis(const host_packet& packet, const words& carrier, bool answered, std::uint32_t number);

  // A frame that the guest sends on channel `number`.
  void frame(const words& message, std::span<const std::byte> bytes, std::uint32_t number);

  void control(const words& message, std::span<const std::byte> bytes);

  // The guest is done with a packet's sections; what is in them may change from here on.
  void completed(const host_packet& packet, std::uint32_t number);

  vmbus_host* host_;
  std::deque<host_device> further_;         // channel 1 and on; the host has their addresses
  std::set<std::uint32_t> offered_further_; // and not withdrawn
  bool gave_channels_ = false;
  std::uint64_t guest_ = 0; // counts the openings and closings of the first channel
  // The control message being answered: its type and its object, or 0.
  std::array<std::uint32_t, 2> asked_{};
  bool configured_ = false, named_ = false, revoked_ = false;
  std::uint32_t receive_gpadl_ = 0, part_ = 0;
  std::vector<bool> sections_;                       // lent to the guest
  std::map<std::uint64_t, transfer_type> transfers_; // not completed
  std::size_t lent_count_ = 0;
  std::uint64_t next_id_ = 1'000'000, link_count_ = 0;
  std::deque<send_type> held_;
  // What waits for room in each channel's ring.
  std::map<std::uint32_t, std::deque<std::function<bool(host_channel&)>>> outbox_;
};

} // namespace vtr::hyperv::testing

#include <vtr/hyperv/testing/detail/netvsp_channels_impl.hpp> // IWYU pragma: export
#include <vtr/hyperv/testing/detail/netvsp_model_impl.hpp>    // IWYU pragma: export

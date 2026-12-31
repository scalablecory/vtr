// The bodies of netvsp_model.hpp's functions for an adapter with several channels: the request
// for them, their offers, the table for receiving, and their going. Declarations and contracts
// are in `../netvsp_model.hpp`, which includes this file at its end; included first, it includes
// netvsp_model.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/hyperv/testing/netvsp_model.hpp> // IWYU pragma: keep

namespace vtr::hyperv::testing {

inline void netvsp::serve(host_device& of, std::uint32_t number) {
  of.on_open = [this, number](vmbus_host&, host_channel&) {
    if (number == 0)
      forget();
    else
      forget_channel(number);
  };
  of.on_close = [this, number](vmbus_host& host, host_channel& closed) {
    if (number != 0)
      return forget_channel(number);
    if (host.version != 0 && !closed.revoked) // not a guest that leaves the bus at once
      for (std::uint32_t each = 1; each <= further_.size(); ++each)
        // One that was withdrawn closes in its own time, whatever the guest says.
        if (const host_channel* const other = channel(each);
            other != nullptr && other->open && !other->revoked)
          violation("the first channel closed before the others");
    if (!keeps_further || host.version == 0 || closed.revoked)
      withdraw_further();
    forget();
  };
  of.on_packet = [this, number](vmbus_host&, host_channel&, const host_packet& packet) {
    take(packet, number);
  };
  of.on_space = [this, number](vmbus_host&, host_channel&) { flush(number); };
}

inline host_device& netvsp::further(std::uint32_t number) {
  while (further_.size() < number) {
    const auto next = static_cast<std::uint32_t>(further_.size() + 1);
    host_device& made = further_.emplace_back();
    made.subchannel = static_cast<std::uint16_t>(next);
    serve(made, next);
  }
  return further_[number - 1];
}

inline void netvsp::later(vtr::time::duration delay, std::function<void()> what) {
  if (delay.ns == 0)
    return what();
  host_->clock().after(delay, [this, now = guest_, what = std::move(what)] {
    if (guest_ == now)
      what();
  });
}

inline void netvsp::ask_channels(std::uint64_t id, const words& message, bool answered) {
  asked_for.push_back(message[2]);
  if (version < 0x50000 || !initialized || !answered || message[1] != 1 || message[2] == 0 ||
      gave_channels_)
    return violation("a request for channels out of place");
  if (mute_nvsp.contains(133))
    return;
  const std::uint32_t given = channels_status == 1 ? std::min(message[2], most_further) : 0;
  gave_channels_ = given != 0;
  later(channels_answered_after, [this, id, given] {
    answer(id, {133, channels_status, says_it_gives.value_or(given)});
    for (std::uint32_t number = 1; number <= given; ++number) {
      const auto extra = offered_after.find(number);
      if (!never_offered.contains(number))
        later(extra == offered_after.end() ? host_->delay : extra->second,
              [this, number] { offer_further(number); });
    }
  });
}

inline void netvsp::offer_further(std::uint32_t number) {
  host_device& of = further(number);
  of.type = device.type;
  of.instance = device.instance;
  offered_further_.insert(number);
  host_->add(of); // does nothing for one that it kept, until the guest releases that
}

inline void netvsp::take_away(std::uint32_t number) {
  if (number == 0)
    return host_->rescind(device);
  offered_further_.erase(number);
  host_->rescind(further(number));
}

inline void netvsp::withdraw_further() {
  for (const std::uint32_t number : std::exchange(offered_further_, {}))
    host_->rescind(further(number));
}

inline void netvsp::take_all_away() {
  withdraw_further();
  host_->rescind(device);
}

inline void netvsp::forget_channel(std::uint32_t number) {
  outbox_[number].clear();
  std::erase_if(held_, [number](const send_type& each) { return each.channel == number; });
  std::erase_if(transfers_, [this, number](const auto& each) {
    if (each.second.channel != number)
      return false;
    for (const std::size_t section : each.second.sections)
      sections_[section] = false;
    lent_count_ -= each.second.sections.size();
    return true;
  });
}

inline void netvsp::capabilities_asked(std::uint32_t id, const words& message,
                                       std::span<const std::byte> bytes) {
  // The question holds the structure's own head: what it is, its revision and its size.
  if (message[5] != 20 || message[4] < 4 || bytes.size() < 28 + std::size_t{message[4]} ||
      bytes[28] != std::byte{0x88} || load_le16(bytes, 30) < switch_spread::capabilities_bytes)
    return violation("a malformed question for what the switch can spread");
  if (version < 0x50000)
    return reply({0x80000004, 24, id, 0xc00000bb, 0, 0});
  const auto said = spread.capabilities();
  words out = {0x80000004, static_cast<std::uint32_t>(24 + said.size()), id,
               0,          static_cast<std::uint32_t>(said.size()),      16};
  out.resize(6 + (said.size() + 3) / 4);
  std::memcpy(&out[6], said.data(), said.size());
  reply(std::move(out));
}

inline std::uint32_t netvsp::take_table(std::span<const std::byte> value) {
  if (version < 0x50000 || spread.refuses(value))
    return 0xc00000bb;
  std::vector<bool> open;
  words usable;
  bool withdrawn = false; // one of them, which the guest may not have heard
  for (std::uint32_t number = 0; number <= further_.size(); ++number) {
    const host_channel* const each = channel(number);
    withdrawn = withdrawn || (each != nullptr && each->revoked);
    open.push_back(each != nullptr && each->open);
    if (open.back())
      usable.push_back(number);
  }
  if (const char* const wrong = spread.take(value, open)) {
    if (!withdrawn)
      violation(wrong);
    return 0xc0010015;
  }
  // Its own wish for what the guest sends, which is not the guest's table.
  words wish(16);
  if (!mute_send_table && zeros_first)
    say_send_table(wish);
  for (std::size_t i = 0; spread.hashing && i < wish.size(); ++i)
    wish[i] = usable[(i + 1) % usable.size()];
  if (!mute_send_table)
    say_send_table(wish);
  return 0;
}

inline void netvsp::say_send_table(const words& table) {
  words message(10);
  message[0] = 134;
  message[1] = static_cast<std::uint32_t>(table.size());
  message[2] = 40;
  message.insert(message.end(), table.begin(), table.end());
  if (edit)
    edit(message);
  say_whole(6, 0, 0, {}, message);
}

} // namespace vtr::hyperv::testing

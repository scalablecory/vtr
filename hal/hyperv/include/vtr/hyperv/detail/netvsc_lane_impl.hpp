// The bodies of netvsc_lane: frames both ways over one channel. Included by the source file of
// each owner, which instantiates them. What ends a lane is remembered in failed_, as poll() has
// no caller to throw to; the next call throws it.
#pragma once

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/netvsc_lane.hpp>
#include <vtr/io/packet.hpp>

namespace vtr::hyperv {

namespace detail {

inline constexpr int packets_per_poll = 64;
inline constexpr std::uint32_t generation_mask = 0x7fff'ffff;
// The most messages looked for in one range. A host is known to send one.
inline constexpr int messages_per_range = 64;

inline nvsp_message rndis_carrier(bool control) noexcept {
  return {{static_cast<std::uint32_t>(nvsp_type::rndis_packet), control ? 1u : 0u, no_section, 0}};
}
inline std::span<const std::byte> bytes_of(const nvsp_message& message) noexcept {
  return std::as_bytes(std::span(message.words));
}

// The descriptor of a packet that lists guest memory: ranges, each a length, the offset in its
// first page, and the numbers of the pages it touches.
class page_list {
public:
  void add(std::span<const std::byte> memory) noexcept {
    if (memory.empty())
      return;
    const auto address = reinterpret_cast<std::uintptr_t>(memory.data());
    const std::uint64_t offset = address % shared_page_bytes;
    const std::uint64_t pages =
        (offset + memory.size() + shared_page_bytes - 1) / shared_page_bytes;
    VTR_ASSERT(used_ + 1 + pages <= words_.size());
    words_[used_++] = memory.size() | offset << 32;
    for (std::uint64_t i = 0; i < pages; ++i)
      words_[used_++] = address / shared_page_bytes + i;
    words_[0] += std::uint64_t{1} << 32; // the count of ranges
  }
  [[nodiscard]] std::span<const std::byte> bytes() const noexcept {
    return std::as_bytes(std::span(words_).first(used_));
  }

private:
  // The count, then a header in one page, two addresses over two, and the rest of the longest
  // frame.
  std::array<std::uint64_t, 1 + 2 + 3 + 1 + (netvsc_mtu_max + 18) / shared_page_bytes + 2> words_{};
  std::size_t used_ = 1;
};

} // namespace detail

template <class Owner>
void netvsc_lane<Owner>::reset_lane() noexcept {
  failed_.reset();
  again_ = false;
  receive_buffer_ = nullptr;
  receive_bytes_ = section_bytes_ = 0;
  sending_ = received_first_ = received_count_ = 0;
  for (std::uint32_t i = 0; i < slots_.sends.size(); ++i) {
    slots_.sends[i].busy = false;
    slots_.sends[i].next = i + 1;
  }
  free_send_ = 0;
  for (std::uint32_t i = 0; i < slots_.transfers.size(); ++i)
    slots_.transfers[i] = {.next = i + 1};
  free_transfer_ = 0;
  owed_transfer_ = static_cast<std::uint32_t>(slots_.transfers.size());
  transfers_used_ = 0;
}

// --- sending ----------------------------------------------------------------------------

template <class Owner>
netvsc_lane<Owner>::sent netvsc_lane<Owner>::send(const outgoing_packet& packet) noexcept {
  try {
    return channel_.try_send(packet) ? sent::yes : sent::full;
  } catch (const failure& broken) {
    fail(broken);
    return sent::failed;
  }
}

// The host wants an RNDIS message's header in one range, whatever follows.
template <class Owner>
netvsc_lane<Owner>::sent
netvsc_lane<Owner>::send_rndis(std::uint64_t transaction, std::span<const std::byte> header,
                               std::span<const std::byte> front, std::span<const std::byte> rest,
                               bool control) noexcept {
  detail::page_list pages;
  pages.add(header);
  pages.add(front);
  pages.add(rest);
  const nvsp_message carrier = detail::rndis_carrier(control);
  return send({.type = packet_type::gpa_direct,
               .completion_requested = true,
               .transaction = transaction,
               .descriptor = pages.bytes(),
               .payload = detail::bytes_of(carrier)});
}

template <class Owner>
io::outcome<void> netvsc_lane<Owner>::try_transmit(lease frame) {
  if (stage_ != stage::running) {
    frame.reset();
    return io::transmit_failed(io::error::closed);
  }
  if (!failed_ && channel_.ended())
    fail(error::channel_ended);
  if (failed_) {
    frame.reset();
    failed_->raise();
  }
  const std::span<const std::byte> bytes = frame.bytes();
  if (!io::frame_fits(mtu_, bytes)) {
    frame.reset();
    return io::transmit_failed(io::error::invalid_argument);
  }
  const std::uint32_t index = free_send_;
  if (index == slots_.sends.size()) {
    ++stats_.send_full;
    return std::unexpected(io::error::no_buffer_space);
  }
  // An 802.1Q tag goes beside the frame: hosts drop or misread one left in it.
  std::optional<std::uint16_t> tag;
  std::span<const std::byte> front, rest = bytes;
  if (io::vlan_tagged(bytes) && bytes[12] == std::byte{0x81}) {
    tag = static_cast<std::uint16_t>(std::to_integer<unsigned>(bytes[14]) << 8 |
                                     std::to_integer<unsigned>(bytes[15]));
    front = bytes.first(12);
    rest = bytes.subspan(16);
  }
  netvsc_send& slot = slots_.sends[index];
  slot.generation = std::max(1u, (slot.generation + 1) & detail::generation_mask);
  const std::span<std::byte> area(work_.storage() + rndis_request_bytes * index,
                                  rndis_request_bytes);
  const std::size_t header =
      write_rndis_packet(area, static_cast<std::uint32_t>(front.size() + rest.size()), tag);
  const sent outcome = send_rndis(std::uint64_t{slot.generation} << 32 | index, area.first(header),
                                  front, rest, false);
  if (outcome == sent::full) {
    ++stats_.send_full;
    return std::unexpected(io::error::no_buffer_space);
  }
  // Sent, or perhaps sent: either way the host may read it.
  free_send_ = slot.next;
  slot.frame = std::move(frame);
  slot.busy = true;
  ++sending_;
  if (outcome == sent::failed)
    failed_->raise();
  return {};
}

template <class Owner>
void netvsc_lane<Owner>::ask_for_room() noexcept {
  constexpr std::size_t longest = 128;
  if (channel_.request_space(longest))
    again_ = true;
}

template <class Owner>
void netvsc_lane<Owner>::ending::raise() const {
  if (channel)
    vtr::raise<io_failure>(*channel);
  vtr::raise<io_failure>(said);
}
template <class Owner>
void netvsc_lane<Owner>::check() const {
  if (failed_)
    failed_->raise();
}

template <class Owner>
void netvsc_lane<Owner>::end(ending why) noexcept {
  if (!failed_)
    failed_ = why;
  owner().ended();
}
template <class Owner>
void netvsc_lane<Owner>::fail(const failure& why) noexcept {
  fail(why.domain() == &hyperv_errors ? static_cast<error>(why.detail()) : error::other_status);
}

// --- receiving --------------------------------------------------------------------------

template <class Owner>
bool netvsc_lane<Owner>::poll() noexcept {
  bool progress = false;
  if (stage_ != stage::idle && stage_ != stage::lost && !failed_)
    progress = serve();
  // Last, as what it resumes may destroy the device.
  return deliver() || progress;
}

template <class Owner>
bool netvsc_lane<Owner>::serve() noexcept {
  if (channel_.ended()) {
    fail(error::channel_ended);
    return true;
  }
  again_ = false;
  int packets = 0;
  // A packet is read only when those before it are completed or held: one slot is then free.
  while (packets < detail::packets_per_poll && complete_transfers() && !failed_) {
    std::optional<incoming_packet> packet;
    try {
      packet = channel_.try_receive(slots_.packet);
    } catch (const failure& broken) {
      fail(broken);
    }
    if (!packet)
      break;
    ++packets;
    handle(*packet);
  }
  if (packets < detail::packets_per_poll) // else there may be more to read
    owner().caught_up();
  if (!failed_) {
    owner().speak();
    (void)complete_transfers();
  }
  owner().served();
  return packets != 0 || again_ || failed_.has_value();
}

template <class Owner>
void netvsc_lane<Owner>::handle(const incoming_packet& packet) noexcept {
  if (packet.type == packet_type::completion)
    on_completion(packet);
  else if (packet.type == packet_type::transfer_pages)
    on_transfer(packet);
  else
    ++stats_.unexpected; // news of accelerated networking and send tables, not used here
}

template <class Owner>
void netvsc_lane<Owner>::on_completion(const incoming_packet& packet) noexcept {
  const nvsp_message message = read_nvsp(packet.payload);
  const std::uint64_t transaction = packet.transaction;
  const bool good =
      message.type() == nvsp_type::rndis_packet_complete && message.words[1] == nvsp_success;
  if ((transaction & own_transaction) != 0)
    return owner().on_own_completion(transaction, message, good);
  const auto index = static_cast<std::uint32_t>(transaction);
  if (index >= slots_.sends.size() || !slots_.sends[index].busy ||
      slots_.sends[index].generation != transaction >> 32) {
    ++stats_.unexpected;
    return;
  }
  netvsc_send& slot = slots_.sends[index];
  slot.frame.reset();
  slot.busy = false;
  slot.next = std::exchange(free_send_, index);
  --sending_;
  ++(good ? stats_.sent : stats_.send_failed);
}

// Frames, or a control message, in the receive buffer. The packet's own words were copied out
// of the ring; what they point to was not.
template <class Owner>
void netvsc_lane<Owner>::on_transfer(const incoming_packet& packet) noexcept {
  const std::uint32_t index = free_transfer_;
  netvsc_transfer& transfer = slots_.transfers[index];
  free_transfer_ = transfer.next;
  ++transfers_used_;
  transfer = {.transaction = packet.transaction, .status = nvsp_success};

  struct {
    std::uint16_t buffer = 0, reserved = 0;
    std::uint32_t ranges = 0;
  } head;
  const std::span<const std::byte> descriptor = packet.descriptor;
  if (descriptor.size() >= sizeof head)
    std::memcpy(&head, descriptor.data(), sizeof head);
  const nvsp_message carrier = read_nvsp(packet.payload);
  // RNDIS's channel: 1 is control and 0 data. Hyper-V's own firmware says 2 for data, so any
  // other number stands for data (decision 0202).
  const bool control = carrier.words[1] == 1;
  if (carrier.type() != nvsp_type::rndis_packet || head.buffer != receive_buffer_id ||
      head.ranges >= descriptor.size() / 8) {
    head.ranges = 0;
    transfer.status = nvsp_failure;
    ++stats_.receive_malformed;
  }
  for (std::uint32_t i = 1; i <= head.ranges; ++i) {
    std::array<std::uint32_t, 2> range; // length, offset
    std::memcpy(range.data(), descriptor.data() + std::size_t{8} * i, sizeof range);
    if (!on_range(range[1], range[0], index, control)) {
      transfer.status = nvsp_failure;
      ++stats_.receive_malformed;
    }
  }
  if (transfer.frames_left == 0)
    owe(index);
}

// The messages in one part of the receive buffer; [MS-RNDIS] 2.2.14 lets a transfer carry
// several packets. False if there is not even one, or one that is on the wrong channel, which
// 3.1.5 calls a protocol violation.
template <class Owner>
bool netvsc_lane<Owner>::on_range(std::uint32_t offset, std::uint32_t bytes, std::uint32_t transfer,
                                  bool control) noexcept {
  if (offset > receive_bytes_ || bytes > receive_bytes_ - offset || bytes > section_bytes_)
    return false;
  for (int i = 0; i < detail::messages_per_range; ++i) {
    std::array<std::uint32_t, 2> head{}; // type, length
    if (bytes >= sizeof head)
      std::memcpy(head.data(), receive_buffer_ + offset, sizeof head);
    const std::uint32_t length = head[1];
    // After the first, what is not a packet is padding.
    const bool frame = static_cast<rndis_type>(head[0]) == rndis_type::packet;
    if (length < sizeof head || length > bytes || (i != 0 && !frame))
      return i != 0;
    if (frame == control)
      return false;
    if (control) {
      owner().on_control(offset, length);
      return true;
    }
    owner().heard();
    // One slot for a packet stays free, for the completions and control messages behind this.
    if ((stage_ != stage::running && stage_ != stage::starting) ||
        received_count_ == slots_.received.size() || transfers_used_ == slots_.transfers.size()) {
      ++stats_.receive_dropped;
    } else {
      const std::size_t at = (received_first_ + received_count_) % slots_.received.size();
      slots_.received[at] = {.offset = offset, .bytes = length, .transfer = transfer};
      ++received_count_;
      ++slots_.transfers[transfer].frames_left;
    }
    offset += length;
    bytes -= length;
  }
  return true;
}

// The next frame that can be delivered, copied to `buffer`, or why it could not be.
template <class Owner>
std::optional<io::completion<std::size_t>> netvsc_lane<Owner>::take(lease& buffer) noexcept {
  while (received_count_ != 0) {
    const netvsc_received next = slots_.received[received_first_];
    received_first_ = (received_first_ + 1) % slots_.received.size();
    --received_count_;
    std::array<std::byte, rndis_head_bytes> copy;
    const std::size_t copied = std::min<std::size_t>(next.bytes, copy.size());
    std::memcpy(copy.data(), receive_buffer_ + next.offset, copied);
    const auto frame = parse_rndis_packet(std::span(copy).first(copied), next.bytes);
    // A tag goes after the two addresses.
    if (!frame || (frame->tag && frame->bytes < io::ethernet_header_bytes)) {
      ++stats_.receive_malformed;
      frame_done(next, false);
      continue;
    }
    const std::byte* from = receive_buffer_ + next.offset + frame->offset;
    std::uint32_t left = frame->bytes;
    const std::uint32_t total =
        left + static_cast<std::uint32_t>(frame->tag ? io::vlan_tag_bytes : 0);
    buffer.clear();
    if (total > buffer.capacity()) {
      ++stats_.receive_too_long;
      frame_done(next, true);
      return io::completion<std::size_t>{std::unexpected(io::error::message_too_long),
                                         std::move(buffer)};
    }
    std::byte* to = buffer.storage();
    if (frame->tag) {
      const std::array<std::byte, 4> tag = {std::byte{0x81}, std::byte{0},
                                            static_cast<std::byte>(*frame->tag >> 8),
                                            static_cast<std::byte>(*frame->tag)};
      std::memcpy(to, from, 12);
      std::memcpy(to + 12, tag.data(), tag.size());
      to += 16;
      from += 12;
      left -= 12;
    }
    std::memcpy(to, from, left);
    buffer.commit(total);
    ++stats_.received;
    frame_done(next, true);
    return io::completion<std::size_t>{std::size_t{total}, std::move(buffer)};
  }
  return std::nullopt;
}

template <class Owner>
void netvsc_lane<Owner>::frame_done(const netvsc_received& frame, bool good) noexcept {
  netvsc_transfer& transfer = slots_.transfers[frame.transfer];
  if (!good)
    transfer.status = nvsp_failure;
  if (--transfer.frames_left == 0)
    owe(frame.transfer);
}

template <class Owner>
void netvsc_lane<Owner>::drop_received() noexcept {
  while (received_count_ != 0) {
    frame_done(slots_.received[received_first_], true);
    received_first_ = (received_first_ + 1) % slots_.received.size();
    --received_count_;
    ++stats_.receive_dropped;
  }
}

// The host is to get the packet's part of the receive buffer back.
template <class Owner>
void netvsc_lane<Owner>::owe(std::uint32_t transfer) noexcept {
  slots_.transfers[transfer].next = std::exchange(owed_transfer_, transfer);
}

// False if the ring had no room for them all, or is broken.
template <class Owner>
bool netvsc_lane<Owner>::complete_transfers() noexcept {
  while (owed_transfer_ != slots_.transfers.size()) {
    netvsc_transfer& transfer = slots_.transfers[owed_transfer_];
    const nvsp_message answer{
        {static_cast<std::uint32_t>(nvsp_type::rndis_packet_complete), transfer.status}};
    const sent outcome = send({.type = packet_type::completion,
                               .transaction = transfer.transaction,
                               .payload = detail::bytes_of(answer)});
    if (outcome == sent::full)
      ask_for_room();
    if (outcome != sent::yes)
      return false;
    const std::uint32_t done = std::exchange(owed_transfer_, transfer.next);
    transfer.next = std::exchange(free_transfer_, done);
    --transfers_used_;
  }
  return true;
}

// --- a receive() ------------------------------------------------------------------------

template <class Owner>
bool netvsc_lane<Owner>::deliver() noexcept {
  if (waiter_ == nullptr || !waiter_->finish())
    return false;
  receive_awaiter* const waiter = std::exchange(waiter_, nullptr);
  waiter->cancel_.unregister();
  waiter->handle_.resume();
  return true;
}

// Whether there is a result now. Canceled is what it says from the start.
template <class Owner>
bool netvsc_lane<Owner>::receive_awaiter::finish() noexcept {
  if (canceled_)
    return true;
  if (lane_->stage_ != stage::running && lane_->stage_ != stage::starting) {
    result_.status = std::unexpected(io::error::closed);
    return true;
  }
  auto taken = lane_->take(result_.buffer);
  if (!taken) {
    failed_ = lane_->failed_;
    return failed_.has_value();
  }
  result_ = std::move(*taken);
  return true;
}

template <class Owner>
bool netvsc_lane<Owner>::receive_awaiter::await_ready() noexcept {
  VTR_ASSERT(lane_->waiter_ == nullptr);
  canceled_ = token_.requested();
  return finish();
}

template <class Owner>
void netvsc_lane<Owner>::receive_awaiter::await_suspend(std::coroutine_handle<> handle) noexcept {
  handle_ = handle;
  lane_->waiter_ = this;
  cancel_.owner = this;
  // The next poll() ends it: a cancellation callback resumes nothing.
  token_.register_callback(cancel_, [](io::cancel_registration* registration) noexcept {
    static_cast<cancel_type*>(registration)->owner->canceled_ = true;
  });
}

template <class Owner>
io::completion<std::size_t> netvsc_lane<Owner>::receive_awaiter::await_resume() {
  if (failed_) {
    result_.buffer.reset();
    failed_->raise();
  }
  return io::packet_received(std::move(result_));
}

} // namespace vtr::hyperv

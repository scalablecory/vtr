// The adapter's channel: frames both ways, and what else the host says. What ends the device is
// remembered in failed_, as poll() has no caller to throw to; the next call throws it.
#include <algorithm>
#include <cstring>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/netvsc.hpp>
#include <vtr/io/packet.hpp>

namespace vtr::hyperv {

namespace {

constexpr int packets_per_poll = 64;
constexpr std::uint64_t own_transaction = std::uint64_t{1} << 63; // not a frame's
constexpr std::uint32_t generation_mask = 0x7fff'ffff;
// The most messages looked for in one range. A host is known to send one.
constexpr int messages_per_range = 64;

nvsp_message rndis_carrier(bool control) noexcept {
  return {{static_cast<std::uint32_t>(nvsp_type::rndis_packet), control ? 1u : 0u, no_section, 0}};
}
std::span<const std::byte> bytes_of(const nvsp_message& message) noexcept {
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

} // namespace

// --- sending ----------------------------------------------------------------------------

netvsc::sent netvsc::send(const outgoing_packet& packet) noexcept {
  try {
    return channel_.try_send(packet) ? sent::yes : sent::full;
  } catch (const failure& broken) {
    fail(broken);
    return sent::failed;
  }
}

// The host wants an RNDIS message's header in one range, whatever follows.
netvsc::sent netvsc::send_rndis(std::uint64_t transaction, std::span<const std::byte> header,
                                std::span<const std::byte> front, std::span<const std::byte> rest,
                                bool control) noexcept {
  page_list pages;
  pages.add(header);
  pages.add(front);
  pages.add(rest);
  const nvsp_message carrier = rndis_carrier(control);
  return send({.type = packet_type::gpa_direct,
               .completion_requested = true,
               .transaction = transaction,
               .descriptor = pages.bytes(),
               .payload = bytes_of(carrier)});
}

io::outcome<void> netvsc::try_transmit(lease frame) {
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
  slot.generation = std::max(1u, (slot.generation + 1) & generation_mask);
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

std::uint64_t netvsc::next_transaction() noexcept { return own_transaction | ++own_transactions_; }

void netvsc::ask_nvsp(const nvsp_message& message) noexcept {
  nvsp_transaction_ = next_transaction();
  // Little else is sent while the device starts, so a full ring is a host that reads nothing.
  if (send({.completion_requested = true,
            .transaction = nvsp_transaction_,
            .payload = bytes_of(message)}) == sent::full)
    fail(error::host_unreachable);
}

void netvsc::tell_nvsp(const nvsp_message& message) noexcept {
  if (send({.payload = bytes_of(message)}) == sent::full)
    fail(error::host_unreachable);
}

// The device's own messages lie after the frames' headers.
std::span<std::byte> netvsc::own_area(const own_message& which) const noexcept {
  const std::size_t index = slots_.sends.size() + (&which == &request_ ? 0 : 1);
  return {work_.storage() + rndis_request_bytes * index, rndis_request_bytes};
}

// Sends the first `bytes` of the request's area, to be answered by `reply` if there is one.
void netvsc::ask_rndis(std::size_t bytes, std::optional<rndis_type> reply) noexcept {
  request_ = {.transaction = next_transaction()};
  reply_type_ = reply;
  if (send_rndis(request_.transaction, own_area(request_).first(bytes), {}, {}, true) == sent::full)
    fail(error::host_unreachable);
}

// [MS-RNDIS] wants every keepalive answered. If several come before one can be, the last is.
void netvsc::answer_keepalive() noexcept {
  if (!keepalive_due_ || keepalive_.transaction != 0)
    return;
  const std::span<std::byte> area = own_area(keepalive_);
  const std::size_t bytes = write_rndis_keepalive_complete(area, keepalive_id_);
  const std::uint64_t transaction = next_transaction();
  const sent outcome = send_rndis(transaction, area.first(bytes), {}, {}, true);
  if (outcome == sent::full)
    return ask_for_room();
  keepalive_due_ = false;
  if (outcome == sent::yes)
    keepalive_.transaction = transaction;
}

// --- the keepalive ([MS-RNDIS] 3.1.2, 3.1.6) ---------------------------------------------
// A tick only counts, so that a message costs a store and no timer. A silence is noticed after
// four whole ticks: keepalive_idle, and up to one tick more.

void netvsc::watch_host() noexcept {
  ticked_ = heard_ = false;
  quiet_ = 0;
  arm_tick();
}
void netvsc::unwatch_host() noexcept {
  ex_->disarm(tick_);
  ticked_ = false;
  probe_ = probe::none;
}
void netvsc::arm_tick() noexcept {
  ex_->arm(tick_, ex_->now() + time::nanoseconds(config_.keepalive_idle.ns / 4));
}

void netvsc::on_tick() noexcept {
  ticked_ = false;
  if (std::exchange(heard_, false)) {
    quiet_ = 0;
    if (!reply_type_) // one that was never sent, or never delivered, is not needed now
      probe_ = probe::none;
    return;
  }
  if (++quiet_ < 4)
    return;
  quiet_ = 0;
  if (probe_ == probe::none)
    probe_ = probe::due;
  else // where [MS-RNDIS] has a RESET, stop() says HALT and closes (decision 0202)
    end({.channel = error::host_timeout, .farewell = true});
}

void netvsc::send_keepalive() noexcept {
  if (probe_ != probe::due || !settled())
    return;
  const std::span<std::byte> area = own_area(request_);
  const std::size_t bytes = write_rndis_keepalive(area, ++request_id_);
  const std::uint64_t transaction = next_transaction();
  switch (send_rndis(transaction, area.first(bytes), {}, {}, true)) {
  case sent::full:
    return ask_for_room();
  case sent::failed:
    return;
  case sent::yes:
    request_ = {.transaction = transaction};
    reply_type_ = rndis_type::keepalive_complete;
    probe_ = probe::asked;
    ++stats_.keepalives;
  }
}

// Has the host interrupt when there is room for a packet of the device's own.
void netvsc::ask_for_room() noexcept {
  constexpr std::size_t longest = 128;
  if (channel_.request_space(longest))
    again_ = true;
}

void netvsc::ending::raise() const {
  if (channel)
    vtr::raise<io_failure>(*channel);
  vtr::raise<io_failure>(said);
}
void netvsc::check() const {
  if (failed_)
    failed_->raise();
}

void netvsc::end(ending why) noexcept {
  if (!failed_)
    failed_ = why;
  link_up_ = false;
  unwatch_host();
  waits_.wake();
}
void netvsc::fail(const failure& why) noexcept {
  fail(why.domain() == &hyperv_errors ? static_cast<error>(why.detail()) : error::other_status);
}

// Whether the question under way has its answer and its memory back.
bool netvsc::settled() const noexcept {
  return nvsp_transaction_ == 0 && request_.transaction == 0 && !reply_type_;
}
// Whether, besides, no packet of either side waits for its completion.
bool netvsc::quiet() const noexcept {
  return settled() && sending_ == 0 && transfers_used_ == 0 && keepalive_.transaction == 0;
}

// --- receiving --------------------------------------------------------------------------

bool netvsc::poll() noexcept {
  bool progress = false;
  if (stage_ != stage::idle && stage_ != stage::lost && !failed_)
    progress = serve();
  // Last, as what it resumes may destroy the device.
  return deliver() || progress;
}

bool netvsc::serve() noexcept {
  if (channel_.ended()) {
    fail(error::channel_ended);
    return true;
  }
  again_ = false;
  int packets = 0;
  // A packet is read only when those before it are completed or held: one slot is then free.
  while (packets < packets_per_poll && complete_transfers() && !failed_) {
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
  if (ticked_ && packets < packets_per_poll) // else there may be more to read
    on_tick();
  if (!failed_) {
    answer_keepalive();
    send_keepalive();
    (void)complete_transfers();
  }
  waits_.wake();
  return packets != 0 || again_ || failed_.has_value();
}

void netvsc::handle(const incoming_packet& packet) noexcept {
  if (packet.type == packet_type::completion)
    on_completion(packet);
  else if (packet.type == packet_type::transfer_pages)
    on_transfer(packet);
  else
    ++stats_.unexpected; // news of accelerated networking and send tables, not used here
}

void netvsc::on_completion(const incoming_packet& packet) noexcept {
  const nvsp_message message = read_nvsp(packet.payload);
  const std::uint64_t transaction = packet.transaction;
  const bool good =
      message.type() == nvsp_type::rndis_packet_complete && message.words[1] == nvsp_success;
  if ((transaction & own_transaction) == 0) {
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
  } else if (transaction == nvsp_transaction_) {
    nvsp_reply_ = message;
    nvsp_transaction_ = 0;
  } else if (transaction == request_.transaction) {
    request_ = {.refused = !good};
    if (!good)
      reply_type_.reset(); // the device never saw the request
  } else if (transaction == keepalive_.transaction) {
    keepalive_ = {};
  } else {
    ++stats_.unexpected;
  }
}

// Frames, or a control message, in the receive buffer. The packet's own words were copied out
// of the ring; what they point to was not.
void netvsc::on_transfer(const incoming_packet& packet) noexcept {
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
bool netvsc::on_range(std::uint32_t offset, std::uint32_t bytes, std::uint32_t transfer,
                      bool control) noexcept {
  if (offset > receive_bytes_ || bytes > receive_bytes_ - offset || bytes > section_bytes_)
    return false;
  for (int i = 0; i < messages_per_range; ++i) {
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
      on_control(offset, length);
      return true;
    }
    heard_ = true;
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

void netvsc::on_control(std::uint32_t offset, std::uint32_t bytes) noexcept {
  std::array<std::byte, rndis_head_bytes> copy;
  const std::size_t copied = std::min<std::size_t>(bytes, copy.size());
  std::memcpy(copy.data(), receive_buffer_ + offset, copied);
  const auto message = parse_rndis_control(std::span(copy).first(copied));
  if (!message) {
    ++stats_.receive_malformed;
    return;
  }
  heard_ = true;
  switch (message->type) {
  case rndis_type::initialize_complete:
  case rndis_type::query_complete:
  case rndis_type::set_complete: {
    if (reply_type_ != message->type || message->request_id != request_id_)
      break;
    reply_type_.reset();
    reply_ = *message;
    const auto value = message->value.first(std::min(message->value.size(), reply_bytes_.size()));
    std::ranges::copy(value, reply_bytes_.begin());
    reply_.value = std::span(reply_bytes_).first(value.size());
    return;
  }
  case rndis_type::keepalive_complete:
    if (reply_type_ != rndis_type::keepalive_complete || message->request_id != request_id_)
      break;
    reply_type_.reset();
    probe_ = probe::none;
    // A device that is being stopped is told HALT in any case.
    if (message->status != rndis_success && stage_ == stage::running)
      end({.said = netvsc_error::refused, .farewell = true});
    return;
  case rndis_type::indicate_status:
    if (message->status == rndis_media_connect || message->status == rndis_media_disconnect)
      link_up_ = message->status == rndis_media_connect;
    else if (message->status == rndis_invalid_data)
      ++stats_.called_invalid;
    return;
  case rndis_type::keepalive:
    keepalive_id_ = message->request_id;
    keepalive_due_ = true;
    return;
  case rndis_type::halt:
    return end({.said = netvsc_error::halted});
  default:
    break;
  }
  ++stats_.unexpected;
}

// The next frame that can be delivered, copied to `buffer`, or why it could not be.
std::optional<io::completion<std::size_t>> netvsc::take(lease& buffer) noexcept {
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

void netvsc::frame_done(const netvsc_received& frame, bool good) noexcept {
  netvsc_transfer& transfer = slots_.transfers[frame.transfer];
  if (!good)
    transfer.status = nvsp_failure;
  if (--transfer.frames_left == 0)
    owe(frame.transfer);
}

void netvsc::drop_received() noexcept {
  while (received_count_ != 0) {
    frame_done(slots_.received[received_first_], true);
    received_first_ = (received_first_ + 1) % slots_.received.size();
    --received_count_;
    ++stats_.receive_dropped;
  }
}

// The host is to get the packet's part of the receive buffer back.
void netvsc::owe(std::uint32_t transfer) noexcept {
  slots_.transfers[transfer].next = std::exchange(owed_transfer_, transfer);
}

// False if the ring had no room for them all, or is broken.
bool netvsc::complete_transfers() noexcept {
  while (owed_transfer_ != slots_.transfers.size()) {
    netvsc_transfer& transfer = slots_.transfers[owed_transfer_];
    const nvsp_message answer{
        {static_cast<std::uint32_t>(nvsp_type::rndis_packet_complete), transfer.status}};
    const sent outcome = send({.type = packet_type::completion,
                               .transaction = transfer.transaction,
                               .payload = bytes_of(answer)});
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

bool netvsc::deliver() noexcept {
  if (waiter_ == nullptr || !waiter_->finish())
    return false;
  receive_awaiter* const waiter = std::exchange(waiter_, nullptr);
  waiter->cancel_.unregister();
  waiter->handle_.resume();
  return true;
}

// Whether there is a result now. Canceled is what it says from the start.
bool netvsc::receive_awaiter::finish() noexcept {
  if (canceled_)
    return true;
  if (device_->stage_ != stage::running && device_->stage_ != stage::starting) {
    result_.status = std::unexpected(io::error::closed);
    return true;
  }
  if (auto taken = device_->take(result_.buffer)) {
    result_ = std::move(*taken);
    return true;
  }
  failed_ = device_->failed_;
  return failed_.has_value();
}

bool netvsc::receive_awaiter::await_ready() noexcept {
  VTR_ASSERT(device_->waiter_ == nullptr);
  canceled_ = token_.requested();
  return finish();
}

void netvsc::receive_awaiter::await_suspend(std::coroutine_handle<> handle) noexcept {
  handle_ = handle;
  device_->waiter_ = this;
  cancel_.owner = this;
  // The next poll() ends it: a cancellation callback resumes nothing.
  token_.register_callback(cancel_, [](io::cancel_registration* registration) noexcept {
    static_cast<cancel_type*>(registration)->owner->canceled_ = true;
  });
}

io::completion<std::size_t> netvsc::receive_awaiter::await_resume() {
  if (failed_) {
    result_.buffer.reset();
    failed_->raise();
  }
  return io::packet_received(std::move(result_));
}

} // namespace vtr::hyperv

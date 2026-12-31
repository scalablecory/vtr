// Packets and interrupts of open channels.
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/vmbus.hpp>
#include <vtr/hyperv/vmbus_channel.hpp>

namespace vtr::hyperv {

vmbus_channel::~vmbus_channel() {
  VTR_ASSERT(waits_.empty());
  if (vmbus_interrupts* const attached = interrupts_.load(std::memory_order_acquire))
    attached->detach(*this);
  if (offer_ == nullptr)
    return;
  gpadl_slot& rings = *rings_;
  bus_->separate(*this);
  bus_->let_go(rings);
}

void vmbus_channel::end() noexcept {
  ended_.store(true, std::memory_order_seq_cst);
  // Either this sees the attach, or the attach sees the end (vmbus_interrupts::attach).
  if (vmbus_interrupts* const attached = interrupts_.load(std::memory_order_seq_cst))
    attached->channel_ended();
}

// Wakes the waits that have what they want; those for space ask the host again.
void vmbus_channel::interrupted() noexcept {
  if (out_)
    out_->cancel_request();
  waits_.wake();
}

std::uint16_t vmbus_channel::signal_status() noexcept {
  const std::uint16_t status = detail::signal_event_status(*port_, connection_, 0);
  unsignaled_ = status != 0;
  return status;
}

void vmbus_channel::signal_host() {
  if (const std::uint16_t status = signal_status(); status != 0)
    raise<io_failure>(detail::status_error(status));
}

bool vmbus_channel::try_send(const outgoing_packet& packet) {
  if (ended())
    raise<state_conflict>(error::channel_ended);
  if (packet_bytes(packet.descriptor.size(), packet.payload.size()) > out_->packet_max())
    raise<invalid_argument>(error::packet_too_long);
  switch (out_->try_send(packet)) {
  case send_outcome::full:
    return false;
  case send_outcome::corrupt:
    raise<protocol_failure>(error::ring_corrupt);
  case send_outcome::sent:
    requests_ += packet.completion_requested ? 1 : 0;
    break;
  case send_outcome::sent_signal:
    requests_ += packet.completion_requested ? 1 : 0;
    signal_host();
    break;
  }
  return true;
}

std::optional<incoming_packet> vmbus_channel::try_receive(std::span<std::byte> into) {
  if (ended())
    raise<state_conflict>(error::channel_ended);
  std::optional<incoming_packet> received = in_->try_receive(into);
  std::size_t dropped = 0; // by this call, in bytes
  while (received && received->type == packet_type::completion && requests_ == 0) {
    ++stray_completions_;
    dropped += packet_bytes(received->descriptor.size(), received->payload.size());
    received.reset();
    // A host that writes as fast as this drops would keep the caller here for good.
    if (dropped >= in_->capacity())
      break;
    received = in_->try_receive(into);
  }
  if (in_->take_signal())
    unsignaled_ = true;
  if (unsignaled_) {
    // A refusal is said when there is no packet to give: one that was taken comes once.
    const std::uint16_t status = signal_status();
    if (status != 0 && !received)
      raise<io_failure>(detail::status_error(status));
  }
  if (!received && (in_->corrupt() || dropped >= in_->capacity()))
    raise<protocol_failure>(error::ring_corrupt);
  if (received && received->type == packet_type::completion)
    --requests_;
  return received;
}

// The look may give the host the room it waits for, and nobody need call try_receive() after it.
bool vmbus_channel::has_news() noexcept {
  const bool any = in_->readable();
  if (in_->take_signal())
    (void)signal_status();
  return any || unsignaled_;
}

bool vmbus_channel::request_space(std::size_t bytes) noexcept {
  return ended() || bytes > out_->packet_max() || out_->request_space(bytes);
}

// --- one core's interrupts --------------------------------------------------------------

void vmbus_interrupts::attach(vmbus_channel& channel, channel_user user) noexcept {
  VTR_ASSERT(channel.interrupts_.load(std::memory_order_relaxed) == nullptr);
  channels_[channel.relid_ % bucket_count].push_back(channel);
  if (asks_ && user == channel_user::polls) {
    channel.in_->set_quiet(true);
    channel.next_quiet_ = quiet_;
    quiet_ = &channel;
  }
  channel.interrupts_.store(this, std::memory_order_seq_cst);
  if (channel.ended_.load(std::memory_order_seq_cst))
    some_ended_.store(true, std::memory_order_release);
}

void vmbus_interrupts::asks_before_sleep() noexcept {
  if (asks_)
    return;
  for (const channel_list& bucket : channels_)
    VTR_ASSERT(bucket.empty()); // one that is there already would never be quiet
  asks_ = true;
}

void vmbus_interrupts::detach(vmbus_channel& channel) noexcept {
  VTR_ASSERT(channel.interrupts_.load(std::memory_order_relaxed) == this && channel.waits_.empty());
  for (vmbus_channel** link = &quiet_; *link != nullptr; link = &(*link)->next_quiet_)
    if (*link == &channel) {
      *link = channel.next_quiet_;
      channel.in_->set_quiet(false); // whoever looks at the ring next need not be a loop
      break;
    }
  channel.interrupts_.store(nullptr, std::memory_order_seq_cst);
  channel_list::erase(channel);
}

// Every channel's interrupts are unmasked, also after one that has a packet.
bool vmbus_interrupts::before_sleep() noexcept {
  bool may_sleep = true;
  for (vmbus_channel* each = quiet_; each != nullptr; each = each->next_quiet_)
    may_sleep &= each->in_->before_sleep();
  kept_awake_ += may_sleep ? 0 : 1;
  return may_sleep;
}

void vmbus_interrupts::channel_ended() noexcept {
  some_ended_.store(true, std::memory_order_release);
  if (wake_ != nullptr)
    wake_(context_);
}

void vmbus_interrupts::interrupt(unsigned flag) noexcept {
  progress_ = true;
  bool known = false;
  channels_[flag % bucket_count].for_each([&](vmbus_channel& each) {
    if (each.relid_ != flag)
      return;
    known = true;
    each.interrupted();
  });
  strays_ += known ? 0 : 1;
}

bool vmbus_interrupts::poll() noexcept {
  progress_ = false;
  take_(controller_, *this);
  if (some_ended_.load(std::memory_order_relaxed) &&
      some_ended_.exchange(false, std::memory_order_acquire)) {
    progress_ = true;
    for (channel_list& bucket : channels_)
      bucket.for_each([](vmbus_channel& each) {
        if (each.ended())
          each.interrupted();
      });
  }
  return progress_;
}

} // namespace vtr::hyperv

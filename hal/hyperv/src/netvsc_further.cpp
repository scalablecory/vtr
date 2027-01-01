// A further channel's core: how it takes the channel, lets go of it, and releases what is left.
// The first core's side is in netvsc_lanes.cpp.
#include <cstddef>
#include <optional>
#include <span>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/detail/netvsc_lane_impl.hpp>
#include <vtr/hyperv/detail/netvsc_records.hpp>
#include <vtr/hyperv/netvsc_further.hpp>

namespace vtr::hyperv {

template class netvsc_lane<netvsc_further>;

namespace {
// UDP in IPv4 or IPv6 to a multicast address, not to all.
bool is_group_datagram(std::span<const std::byte> frame) noexcept {
  const auto at = [&](std::size_t place) { return std::to_integer<unsigned>(frame[place]); };
  if (frame.size() < 34 || (at(0) & 1) == 0 || at(0) == 0xff)
    return false;
  const unsigned type = at(12) << 8 | at(13);
  return (type == 0x0800 && at(23) == 17) || (type == 0x86dd && at(20) == 17);
}
} // namespace

netvsc_further::~netvsc_further() {
  VTR_ASSERT(state() == lane_state::none); // else a frame of the core's is lost with it
  VTR_ASSERT(waiter_ == nullptr);
}

void netvsc_further::join(const lane_core& core) noexcept {
  VTR_ASSERT(presence_.load(std::memory_order_relaxed) == presence::unknown);
  core_ = core;
  drain_.owner = this;
  drain_.on_fire = [](exec::timer* timer) noexcept {
    static_cast<drain_timer*>(timer)->owner->late_ = true; // for the next poll
  };
  presence_.store(presence::there, std::memory_order_release);
  first_();
}

void netvsc_further::stay_out() noexcept {
  VTR_ASSERT(presence_.load(std::memory_order_relaxed) == presence::unknown);
  presence_.store(presence::out, std::memory_order_release);
  first_();
}

bool netvsc_further::poll() noexcept {
  bool progress = false;
  switch (state()) {
  case lane_state::none:
  case lane_state::detached:
    return false;
  case lane_state::returned:
    release_frames();
    return true;
  case lane_state::open: {
    // The first core may take it back at this moment.
    lane_state seen = lane_state::open;
    if (!state_.compare_exchange_strong(seen, lane_state::attached, std::memory_order_acquire))
      return false;
    attach();
    progress = true;
    break;
  }
  case lane_state::attached:
    break;
  case lane_state::ending:
    return wind_down();
  }
  if (stage_ == stage::starting && go_->load(std::memory_order_acquire)) {
    stage_ = stage::running;
    progress = true;
  }
  return netvsc_lane::poll() || progress;
}

std::optional<io::completion<std::size_t>> netvsc_further::try_receive(lease& buffer) noexcept {
  auto got = netvsc_lane::try_receive(buffer);
  if (got && got->status && is_group_datagram(std::as_const(got->buffer).bytes()))
    ++to_groups_;
  return got;
}

void netvsc_further::attach() noexcept {
  work_ = std::move(gift_.work);
  records_ = std::move(gift_.records);
  lay_out(gift_.slots);
  reset_lane();
  receive_buffer_ = gift_.receive_buffer;
  receive_bytes_ = gift_.receive_bytes;
  section_bytes_ = gift_.section_bytes;
  mtu_ = gift_.mtu;
  mac_ = gift_.mac;
  drain_timeout_ = gift_.drain_timeout;
  go_ = gift_.go;
  late_ = owes_ = false;
  stage_ = stage::starting;
  core_.interrupts->attach(channel_, channel_user::polls);
}

// Nothing new goes out. What came is read and given back, and what went out is waited for, until
// all is quiet, the time is over, or the channel is of no use any more.
bool netvsc_further::wind_down() noexcept {
  if (stage_ != stage::stopping) {
    stage_ = stage::stopping;
    drop_received();
    core_.executor->arm(drain_, core_.executor->now() + drain_timeout_);
  }
  caught_up_ = false;
  const bool progress = netvsc_lane::poll();
  const bool quiet = caught_up_ && sending_ == 0 && transfers_used_ == 0;
  if (!quiet && !failed_ && !late_)
    return progress;
  core_.executor->disarm(drain_);
  core_.interrupts->detach(channel_);
  owes_ = transfers_used_ != 0;
  stage_ = stage::idle;
  change(lane_state::detached, first_);
  return true;
}

void netvsc_further::release_frames() noexcept {
  for (netvsc_send& each : slots_.sends)
    if (each.busy) {
      each.frame.reset();
      each.busy = false;
      ++stats_.send_failed;
    }
  sending_ = 0;
  change(lane_state::none, first_);
}

void netvsc_further::ended() noexcept {
  if (!broken_.exchange(true, std::memory_order_release))
    first_();
}

} // namespace vtr::hyperv

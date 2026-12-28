// The bodies of dwc2::host's member functions for split transactions (vtr/dwc2/splits.hpp,
// which explains them; dwc2.hpp declares them). Part of splits.hpp, which includes it at its
// end.
#pragma once

#include <vtr/dwc2/splits.hpp> // IWYU pragma: keep
#include <vtr/usb/hub.hpp>

namespace vtr::dwc2 {

namespace detail {
// Microframes from `then` to `now`, by HFNUM's 14-bit count; negative: `then` is to come.
constexpr int microframes(std::uint32_t now, std::uint32_t then) noexcept {
  const auto apart = static_cast<int>((now - then) & bits::hfnum_mask);
  return apart > static_cast<int>(bits::hfnum_mask / 2)
             ? apart - static_cast<int>(bits::hfnum_mask) - 1
             : apart;
}
// Interrupt splits (11.18.4): the last microframe of a frame a start split goes in, and the
// complete splits' first and last, counted from the start split's.
inline constexpr unsigned split_last_start = 3;
inline constexpr int split_first_complete = 2, split_last_complete = 4;
inline constexpr std::uint32_t microframe_ns = 125'000;
// The longest an interrupt packet of `bytes` takes a TT, in ns: 5.11.3's bus times with every
// bit stuffed that can be, and the TT's think time at its longest (table 11-13).
constexpr std::uint32_t split_ns(bool low_speed, std::uint32_t bytes) noexcept {
  const std::uint32_t bits = 3 + bytes * 28 / 3; // 7/6 of 8 bits a byte
  constexpr std::uint32_t think = 2'666;
  return think + (low_speed ? 64'107 + 2 * 333 + 677 * bits : 9'107 + 84 * bits);
}
static_assert(split_ns(true, split_max_low_speed_packet) <= 3 * microframe_ns &&
              split_ns(false, split_max_packet) <= 3 * microframe_ns); // alone, each one fits
} // namespace detail

template <regs::bus B, machine::dma_domain Dma>
std::uint16_t host<B, Dma>::microframe() noexcept {
  return static_cast<std::uint16_t>(r_.template read<reg::hfnum>().raw() & bits::hfnum_mask);
}

// False for a transfer that cannot be done in splits.
template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::split_admit(unsigned c) noexcept
  requires translates_transactions
{
  auto& split = split_.channels[c];
  const usb::transfer& t = *ch_[c].t;
  const usb::pipe& p = *t.p;
  split = {};
  if (p.speed == usb::speed::high)
    return true;
  split.route = p.address == 0 ? split_.reset : split_.routes[p.address & 0x7f];
  split.active = split.route.port != 0;
  if (!split.active)
    return true;
  if (p.max_packet == 0 ||
      p.max_packet > (p.speed == usb::speed::low ? split_max_low_speed_packet : split_max_packet))
    return false;
  // The next packet's place in the buffer has to be aligned: with another packet size an IN is
  // one packet (start()), and an OUT may not be more.
  if (p.max_packet % 4 == 0 ||
      (p.type != usb::transfer_type::control && p.dir == usb::direction::in))
    return true;
  return p.type != usb::transfer_type::control && t.buffer.size() <= p.max_packet;
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::split_begin(unsigned c, std::uint32_t pid, std::uint32_t address) noexcept
  requires translates_transactions
{
  auto& split = split_.channels[c];
  split.address = address;
  split.pid = pid;
  split.done = split.packets = 0;
  split.complete = false;
  split.errors = split.refusals = 0;
  split_send(c);
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::split_wait(unsigned c, std::uint32_t due) noexcept
  requires translates_transactions
{
  auto& split = split_.channels[c];
  split.waiting = true;
  split.due = static_cast<std::uint16_t>(due & bits::hfnum_mask);
  split_watch_frames();
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::split_watch_frames() noexcept
  requires translates_transactions
{
  if (!split_.on_sof) {
    split_.on_sof = true;
    r_.template write<reg::gintmsk>(r_.template read<reg::gintmsk>().raw() | bits::gintsts_sof);
  }
}

// The channels whose microframe has come go on; the SOF interrupt is masked again with none
// left.
template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::split_sof() noexcept
  requires translates_transactions
{
  r_.template write<reg::gintsts>(bits::gintsts_sof); // acknowledged
  bool sent = false, waiting = false;
  for (unsigned c = 0; c < channels_; ++c) {
    auto& split = split_.channels[c];
    if (split.waiting && detail::microframes(microframe(), split.due) >= 0) {
      split.waiting = false;
      split_send(c);
      sent = true;
    }
    waiting |= split.waiting;
    if (split_.clearing && ch_[c].t == &split_.clear_request) {
      waiting = true;
      if (!ch_[c].halting && detail::microframes(microframe(), split_.clear_started) >=
                                 static_cast<int>(split_clear_microframes)) {
        halt(c);
        sent = true;
      }
    }
  }
  if (!waiting) {
    split_.on_sof = false;
    r_.template write<reg::gintmsk>(r_.template read<reg::gintmsk>().raw() & ~bits::gintsts_sof);
  }
  return sent;
}

// The packet's next transaction, now or, for an interrupt endpoint, in its microframe. One
// that is enabled now runs in the next.
template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::split_send(unsigned c) noexcept
  requires translates_transactions
{
  auto& split = split_.channels[c];
  const chan& ch = ch_[c];
  const usb::pipe& p = *ch.t->p;
  std::uint32_t hcchar = characteristics(c);
  if (p.type == usb::transfer_type::interrupt) {
    const std::uint32_t now = microframe(), next = (now + 1) & bits::hfnum_mask;
    if (split.complete && detail::microframes(next, split.started) > detail::split_last_complete) {
      ++split_.stats.late;
      split.complete = false;
      if (ch.in || ++split.errors >= split_tries) { // an IN packet may be lost with the frame
        split_drop(c, io::error::io_failure);
        return;
      }
    }
    if (split.complete && detail::microframes(next, split.started) < detail::split_first_complete) {
      split_wait(c, now + 1);
      return;
    }
    if (!split.complete) {
      const unsigned at = next & 7;
      if (at > detail::split_last_start) {
        split_wait(c, now | 7); // the next frame's first
        return;
      }
      split.ends = split_fits(c, next);
      if (split.ends == 0) {
        ++split_.stats.deferred;
        split_wait(c, at < detail::split_last_start ? next : now | 7);
        return;
      }
      split.started = static_cast<std::uint16_t>(next);
    }
    hcchar |= bits::hcchar_mc_three | ((next & 1) != 0 ? bits::hcchar_oddfrm : 0);
  }
  split.size = ch.in ? p.max_packet : std::min<std::uint32_t>(p.max_packet, ch.bytes - split.done);
  // A complete split of an OUT carries no data.
  const std::uint32_t bytes = split.complete && !ch.in ? 0 : split.size;
  write_ch(c, reg::hcint, bits::hcint_all);
  write_ch(c, reg::hcintmsk, bits::hcint_chhltd);
  write_ch(c, reg::hcsplt,
           bits::hcsplt_spltena | (split.complete ? bits::hcsplt_compsplt : 0) |
               bits::hcsplt_xactpos_all |
               (std::uint32_t{split.route.hub} << bits::hcsplt_hubaddr_shift) | split.route.port);
  write_ch(c, reg::hctsiz,
           bytes | (1u << bits::hctsiz_pktcnt_shift) | (split.pid << bits::hctsiz_pid_shift));
  write_ch(c, reg::hcdma, split.address + split.done);
  r_.template write<reg::haintmsk>(r_.template read<reg::haintmsk>().raw() | (1u << c));
  barrier::dma_rmb(); // what was read of the buffer before, before it goes back
  barrier::dma_wmb(); // the stage's buffer before the channel starts reading it
  write_ch(c, reg::hcchar, hcchar | bits::hcchar_chena);
}

// A packet that was answered is off the TT, and its channel's `ends` is in the past.
template <regs::bus B, machine::dma_domain Dma>
std::uint32_t host<B, Dma>::split_fits(unsigned c, std::uint32_t at) noexcept
  requires translates_transactions
{
  const auto& split = split_.channels[c];
  const usb::pipe& p = *ch_[c].t->p;
  const std::uint32_t in_frame = at & 7;
  std::uint32_t begins = (in_frame + 1) * detail::microframe_ns; // it has the packet then
  for (unsigned o = 0; o < channels_; ++o) {
    const auto& other = split_.channels[o];
    if (o != c && other.ends != 0 && other.route.hub == split.route.hub &&
        (other.started | 7u) == (at | 7u))
      begins = std::max(begins, other.ends);
  }
  const std::uint32_t ends = begins + detail::split_ns(p.speed == usb::speed::low, p.max_packet);
  const std::uint32_t last = in_frame + static_cast<std::uint32_t>(detail::split_last_complete);
  return ends <= last * detail::microframe_ns ? ends : 0;
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::split_lose(unsigned c) noexcept
  requires translates_transactions
{
  ++split_.stats.abandoned;
  if (split_.lost_count == split_.lost.size()) {
    ++split_.stats.uncleared;
    return;
  }
  split_.lost[split_.lost_count++] = {split_.channels[c].route.hub, usb::tt_buffer(*ch_[c].t->p)};
}

// The hub's endpoint 0 takes one request at a time: this one waits for any that runs.
template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::split_clear(unsigned c) noexcept
  requires translates_transactions
{
  if (split_.lost_count == 0 || split_.clearing)
    return false;
  const auto& lost = split_.lost[0];
  for (unsigned o = 0; o < channels_; ++o)
    if (const usb::transfer* t = ch_[o].t;
        t != nullptr && t->p->address == lost.hub && t->p->endpoint == 0)
      return false;
  split_.hub_pipe = usb::control_pipe(lost.hub, 64, usb::speed::high);
  split_.clear_request.p = &split_.hub_pipe;
  split_.clear_request.setup = usb::clear_tt_buffer(lost.buffer, 1);
  split_.clearing = true;
  split_.clear_started = microframe();
  split_watch_frames();
  start(c, split_.clear_request);
  return true;
}

// The request for lost[0] ended. A control endpoint has a second one, for its IN packets.
template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::split_cleared(bool taken) noexcept
  requires translates_transactions
{
  split_.clearing = false;
  auto& lost = split_.lost[0];
  const bool control = ((lost.buffer >> 11) & 3) == 0;
  if (taken && control && (lost.buffer & usb::tt_buffer_in) == 0) {
    lost.buffer |= usb::tt_buffer_in;
    return;
  }
  ++(taken ? split_.stats.cleared : split_.stats.uncleared);
  --split_.lost_count;
  for (unsigned i = 0; i < split_.lost_count; ++i)
    split_.lost[i] = split_.lost[i + 1];
}

template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::split_may_run(const usb::transfer& t) const noexcept
  requires translates_transactions
{
  const usb::pipe& p = *t.p;
  const std::uint16_t buffer = usb::tt_buffer(p);
  for (unsigned i = 0; i < split_.lost_count; ++i) {
    const auto& lost = split_.lost[i];
    const bool control = p.type == usb::transfer_type::control;
    if (lost.buffer == buffer || (control && lost.buffer == (buffer | usb::tt_buffer_in)) ||
        (p.address == lost.hub && p.endpoint == 0))
      return false;
  }
  return true;
}

// A transaction of channel c ended with `hcint`. Nothing: the stage goes on. Otherwise how the
// stage ended, as a channel without splits would report it; 0 with `halting` set for one that
// was canceled.
template <regs::bus B, machine::dma_domain Dma>
std::optional<std::uint32_t> host<B, Dma>::split_ended(unsigned c, std::uint32_t hcint) noexcept
  requires translates_transactions
{
  auto& split = split_.channels[c];
  chan& ch = ch_[c];
  const usb::pipe& p = *ch.t->p;
  const bool periodic = p.type == usb::transfer_type::interrupt;
  const auto over = [&](std::uint32_t how) {
    ch.halting = split.stopping;
    return std::optional<std::uint32_t>(how);
  };
  if (hcint & bits::hcint_xfercompl) {
    ++split_.stats.packets;
    std::uint32_t moved = split.size;
    if (ch.in) {
      const std::uint32_t left = read_ch(c, reg::hctsiz) & bits::hctsiz_xfersize_mask;
      moved = left <= split.size ? split.size - left : 0;
    }
    split.done += moved;
    ++split.packets;
    split.pid ^= bits::pid_data1; // DATA0 and DATA1 in turn (a SETUP stage has one packet)
    split.complete = false;
    split.errors = split.refusals = 0;
    if (split.done >= ch.bytes || (ch.in && moved < split.size))
      return over(bits::hcint_xfercompl);
    if (split.stopping)
      return over(0);
    split_send(c);
    return std::nullopt;
  }
  if (const std::uint32_t end =
          hcint & (bits::hcint_stall | bits::hcint_bblerr | bits::hcint_ahberr))
    return over(end);
  if ((hcint & bits::hcint_nyet) && split.complete && !(hcint & bits::hcint_xacterr)) {
    ++split_.stats.nyets;
    if (!periodic) {
      if (split.stopping && detail::microframes(microframe(), split.give_up) >= 0) {
        split_lose(c);
        return over(0);
      }
      split_again(c, microframe() + 1u);
      return std::nullopt;
    }
    if (split.stopping)
      return over(0); // the TT drops an interrupt packet at the end of its frame
    if (detail::microframes(microframe() + 1u, split.started) <= detail::split_last_complete) {
      split_send(c);
      return std::nullopt;
    }
    ++split_.stats.late;
    hcint = bits::hcint_xacterr; // no answer in its frame
  }
  if ((hcint & bits::hcint_nak) && !(hcint & bits::hcint_xacterr)) {
    if (periodic || split.stopping)
      return over(periodic ? bits::hcint_nak : 0);
    ++split_.stats.naks;
    split.complete = false;
    split.errors = 0;
    const std::uint32_t now = microframe();
    split_again(c, p.type == usb::transfer_type::control ? now + 1 : (now | 7) + 1);
    return std::nullopt;
  }
  if ((hcint & bits::hcint_ack) && !split.complete && !(hcint & bits::hcint_xacterr)) {
    if (periodic && split.stopping)
      return over(0);
    split.complete = true;
    split_send(c);
    return std::nullopt;
  }
  // A transaction error, a repeat of the last packet (the wrong data PID), an interrupt
  // transaction the core did not fit in, or a halt that says nothing.
  // Given up, a bulk or control packet may be in the TT, even if its start split got no answer.
  if (split.stopping && !split.complete) {
    if (!periodic)
      split_lose(c);
    return over(0);
  }
  // An interrupt IN packet may be lost now: the TT has it from the device, and gives it to nobody
  // else. Only a start split that the core did not send has taken nothing.
  const bool not_sent =
      !split.complete && (hcint & bits::hcint_frmovrun) && !(hcint & bits::hcint_xacterr);
  if (periodic && ch.in && !not_sent) {
    const bool other_pid =
        split.complete && (hcint & bits::hcint_datatglerr) && !(hcint & bits::hcint_xacterr);
    return over(other_pid ? bits::hcint_datatglerr : bits::hcint_xacterr);
  }
  if (++split.errors >= split_tries) {
    if (!periodic)
      split_lose(c);
    const std::uint32_t named = hcint & (bits::hcint_datatglerr | bits::hcint_frmovrun);
    return over(named != 0 ? named : bits::hcint_xacterr);
  }
  ++split_.stats.retries;
  // A bulk or control complete split that failed is asked again: the TT keeps the answer.
  if (periodic || (hcint & bits::hcint_datatglerr))
    split.complete = false;
  split_send(c);
  return std::nullopt;
}

// The transaction again after a refusal: at once, or from the `split_quick_tries`th on at `due`.
template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::split_again(unsigned c, std::uint32_t due) noexcept
  requires translates_transactions
{
  auto& split = split_.channels[c];
  if (split.refusals < split_quick_tries) {
    ++split.refusals;
    split_send(c);
  } else {
    split_wait(c, due);
  }
}

// Channel c's transfer was canceled: it ends here if it waits and the TT has no buffer of it,
// and otherwise at the TT's answer. True if this did anything.
template <regs::bus B, machine::dma_domain Dma>
bool host<B, Dma>::split_cancel(unsigned c) noexcept
  requires translates_transactions
{
  auto& split = split_.channels[c];
  const bool periodic = ch_[c].t->p->type == usb::transfer_type::interrupt;
  if (split.waiting && (periodic || !split.complete)) {
    split_drop(c, io::error::canceled);
    return true;
  }
  if (split.stopping)
    return false;
  split.stopping = true;
  split.give_up =
      static_cast<std::uint16_t>((microframe() + split_drain_microframes) & bits::hfnum_mask);
  return true;
}

// Ends the transfer of a channel that is not enabled, with what moved before.
template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::split_drop(unsigned c, io::error why) noexcept
  requires translates_transactions
{
  usb::transfer& t = *ch_[c].t;
  const bool in = ch_[c].in, data = ch_[c].stage == stage_kind::transfer;
  const std::uint32_t packets = packets_moved(c), moved = end_stage(c);
  if (in && (split_.channels[c].complete || why == io::error::io_failure))
    t.p->in_doubt = true; // the hub may have taken a packet from the device
  if (data && in)
    t.buffer.commit(std::min(moved, t.buffer.tailroom()));
  if (data && (packets & 1))
    t.p->toggle = !t.p->toggle;
  ++(why == io::error::canceled        ? stats_.cancels
     : why == io::error::not_connected ? stats_.port_losses
                                       : stats_.frame_overruns);
  finish(c, std::unexpected(why));
}

// Control transfer `t` succeeded: what it says about where devices are.
template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::split_learn(const usb::transfer& t) noexcept
  requires translates_transactions
{
  const usb::pipe& p = *t.p;
  const usb::setup_packet& s = t.setup;
  const std::uint8_t to_port = usb::request_type::class_ | usb::request_type::to_other;
  if (s.request_type == to_port && s.request == usb::request::set_feature &&
      s.value == usb::hub_feature::port_reset) {
    split_.reset = p.speed == usb::speed::high
                       ? split_route{p.address, static_cast<std::uint8_t>(s.index & 0x7f)}
                       : split_.routes[p.address & 0x7f];
  } else if (s.request_type == usb::request_type::to_device &&
             s.request == usb::request::set_address) {
    split_.routes[s.value & 0x7f] = p.speed == usb::speed::high ? split_route{} : split_.reset;
  }
}

template <regs::bus B, machine::dma_domain Dma>
void host<B, Dma>::split_forget() noexcept
  requires translates_transactions
{
  split_.routes = {};
  split_.reset = {};
  split_.lost_count = split_.clearing ? 1 : 0; // the hubs lose their buffers with the port
}

} // namespace vtr::dwc2

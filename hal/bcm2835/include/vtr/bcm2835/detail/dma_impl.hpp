// The bodies of dma.hpp's functions. Their declarations and contracts are in
// `../dma.hpp`, which includes this file at its end; included first, it includes
// dma.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/barrier/dma.hpp>
#include <vtr/bcm2835/dma.hpp> // IWYU pragma: keep

namespace vtr::bcm2835 {

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
io::result<bool> dma_channel<B, Domain, Clock, Depth, Interrupts>::transfer_ops::submit(
    dma_channel& c, slot& s, const params_type& p) noexcept {
  return c.submit(s, p);
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
auto dma_channel<B, Domain, Clock, Depth, Interrupts>::transfer_ops::finish(dma_channel&,
                                                                            slot& s) noexcept
    -> result_type {
  dma_result<void> st{};
  if (0 > s.result)
    st = std::unexpected(static_cast<dma_error>(-s.result));
  if (s.retained) // the channel is wedged: the leases stay with the slot
    return {st, s.payload.transferred, {}, {}};
  return {st, s.payload.transferred, std::move(s.buffer), std::move(s.payload.second)};
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
auto dma_channel<B, Domain, Clock, Depth, Interrupts>::transfer_ops::fail(
    io::error e, vtr::lease&& buffer) noexcept -> result_type {
  return {std::unexpected(e == io::error::no_buffer_space ? dma_error::no_buffer_space
                          : e == io::error::canceled      ? dma_error::canceled
                          : e == io::error::unsupported   ? dma_error::unsupported
                                                          : dma_error::invalid_argument),
          0,
          std::move(buffer),
          {}};
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
dma_channel<B, Domain, Clock, Depth, Interrupts>::~dma_channel() {
  if (!ready_)
    return;
  if (active_ != nullptr && !wedged_)
    wedged_ = !engine_.stop();
  if (wedged_) {
    (void)active_->buffer.detach();
    (void)active_->payload.second.detach();
    return;
  }
  if (active_ != nullptr)
    unmap_all();
  domain_->unmap_static(std::as_bytes(cbs_));
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
dma_result<void> dma_channel<B, Domain, Clock, Depth, Interrupts>::init() noexcept {
  if (cfg_.channel >= dma_legacy_channels || cbs_.empty() ||
      (reinterpret_cast<std::uintptr_t>(cbs_.data()) & 31u) != 0)
    return std::unexpected(dma_error::invalid_argument);
  if ((cfg_.channel_mask & (1u << cfg_.channel)) == 0)
    return std::unexpected(dma_error::in_use);
  const std::span<const std::byte> cb_bytes = std::as_bytes(cbs_);
  const auto a = domain_->map_static(cb_bytes);
  if (!fits(a, cb_bytes.size()))
    return std::unexpected(dma_error::unaddressable);
  if (!engine_.claim()) {
    domain_->unmap_static(cb_bytes);
    return std::unexpected(dma_error::fault);
  }
  cb_bus_ = static_cast<std::uint32_t>(a->value);
  ready_ = true;
  return {};
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
dma_completion
dma_channel<B, Domain, Clock, Depth, Interrupts>::copy_awaiter::await_resume() noexcept {
  dma_completion c = inner_.await_resume();
  if (!c.destination && dst_)
    c.destination = std::move(dst_);
  return c;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
auto dma_channel<B, Domain, Clock, Depth, Interrupts>::copy(vtr::lease src, vtr::lease dst,
                                                            io::cancel_token t) noexcept
    -> copy_awaiter {
  return {*this, std::move(src), std::move(dst), t};
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
auto dma_channel<B, Domain, Clock, Depth, Interrupts>::to_peripheral(vtr::lease src,
                                                                     dma_peripheral p,
                                                                     io::cancel_token t) noexcept
    -> awaiter {
  return {*this, std::move(src), detail::dma_params{detail::dma_kind::to_peripheral, p}, t};
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
auto dma_channel<B, Domain, Clock, Depth, Interrupts>::from_peripheral(vtr::lease dst,
                                                                       dma_peripheral p,
                                                                       io::cancel_token t) noexcept
    -> awaiter {
  return {*this, std::move(dst), detail::dma_params{detail::dma_kind::from_peripheral, p}, t};
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
bool dma_channel<B, Domain, Clock, Depth, Interrupts>::poll() noexcept {
  bool any = wedged_ && release_quarantined();
  for (;;) {
    if (q_.complete_canceled(-static_cast<std::int64_t>(dma_error::canceled))) {
      any = true;
      continue;
    }
    if (wedged_) {
      if (!fail_next())
        break;
      any = true;
      continue;
    }
    if (active_ == nullptr) {
      if (!start_next())
        break;
      any = active_ == nullptr || any; // a refusal completed at once
      continue;
    }
    if (!step())
      break;
    any = true;
  }
  return any;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
time::instant dma_channel<B, Domain, Clock, Depth, Interrupts>::next_due() const noexcept {
  if (q_.any_canceled() || (active_ != nullptr && !wedged_ && stop_requested_))
    return time::instant::min(); // a cancel for poll() to finish
  if (active_ != nullptr && (!wedged_ || q_.empty()))
    return deadline_;
  return q_.empty() ? time::instant::max() : time::instant::min();
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
std::uint32_t dma_channel<B, Domain, Clock, Depth, Interrupts>::per_block() const noexcept {
  const std::uint32_t hw = lite() ? dma_lite_max : dma_full_max;
  const std::uint32_t cap = cfg_.max_block_bytes & ~3u;
  return cap != 0 && cap < hw ? cap : hw;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
std::uint32_t dma_channel<B, Domain, Clock, Depth, Interrupts>::max_transfer() const noexcept {
  const std::uint64_t per = per_block();
  const std::uint64_t all = per * cbs_.size();
  return all > dma_full_max ? dma_full_max : static_cast<std::uint32_t>(all);
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
const io::op_table_stats&
dma_channel<B, Domain, Clock, Depth, Interrupts>::table_stats() const noexcept {
  return q_.table().stats();
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
io::result<bool>
dma_channel<B, Domain, Clock, Depth, Interrupts>::submit(slot& s,
                                                         const detail::dma_params& p) noexcept {
  const bool copying = p.kind == detail::dma_kind::copy;
  if (!ready_ || (copying && p.second == nullptr))
    return std::unexpected(io::error::invalid_argument);
  const std::uint32_t n = s.buffer.size();
  if (n == 0 || (copying && p.second->size() != n))
    return std::unexpected(io::error::invalid_argument);
  if (n % 4 != 0 || n > max_transfer() ||
      (reinterpret_cast<std::uintptr_t>(s.buffer.bytes().data()) & 3u) != 0 ||
      (copying && (reinterpret_cast<std::uintptr_t>(p.second->bytes().data()) & 3u) != 0) ||
      (!copying && ((p.peripheral.address.value & 3u) != 0 || p.peripheral.dreq > 31)))
    return std::unexpected(io::error::unsupported);
  if constexpr (!Domain::coherent)
    if (p.kind != detail::dma_kind::to_peripheral && !owns_lines(copying ? *p.second : s.buffer))
      return std::unexpected(io::error::unsupported);
  s.payload.p = p;
  s.payload.p.second = nullptr;
  if (copying)
    s.payload.second = std::move(*p.second);
  s.payload.cancel = false;
  s.payload.transferred = 0;
  q_.push(s);
  return false;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
void dma_channel<B, Domain, Clock, Depth, Interrupts>::cancel(slot& s) noexcept {
  s.payload.cancel = true;
  if (&s == active_)
    stop_requested_ = true; // stopped from poll(): a cancel resumes nothing
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
bool dma_channel<B, Domain, Clock, Depth, Interrupts>::fits(
    const std::expected<dma_addr, machine::dma_error>& a, std::uint64_t n) noexcept {
  return a && a->value + n <= 0x1'0000'0000ull;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
bool dma_channel<B, Domain, Clock, Depth, Interrupts>::owns_lines(
    const vtr::lease& written) noexcept {
  const auto first = reinterpret_cast<std::uintptr_t>(written.bytes().data());
  const std::uintptr_t before = first % dma_line_bytes,
                       after = (0 - (first + written.size())) % dma_line_bytes;
  return before <= written.headroom() && after <= written.tailroom();
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
void dma_channel<B, Domain, Clock, Depth, Interrupts>::write_blocks(
    const detail::dma_params& params, std::uint32_t from, std::uint32_t to) noexcept {
  const std::uint32_t per = per_block();
  cb_count_ = (total_ + per - 1) / per;
  std::uint32_t ti = dma_regs::ti_wait_resp;
  if (params.kind == detail::dma_kind::copy)
    ti |= dma_regs::ti_src_inc | dma_regs::ti_dest_inc;
  else if (params.kind == detail::dma_kind::to_peripheral)
    ti |= dma_regs::ti_src_inc | (params.peripheral.dreq != 0 ? dma_regs::ti_dest_dreq : 0u) |
          (std::uint32_t{params.peripheral.dreq} << dma_regs::ti_permap_shift);
  else
    ti |= dma_regs::ti_dest_inc | (params.peripheral.dreq != 0 ? dma_regs::ti_src_dreq : 0u) |
          (std::uint32_t{params.peripheral.dreq} << dma_regs::ti_permap_shift);
  const bool src_inc = (ti & dma_regs::ti_src_inc) != 0,
             dst_inc = (ti & dma_regs::ti_dest_inc) != 0;
  for (std::uint32_t i = 0; i < cb_count_; ++i) {
    const std::uint32_t off = i * per, len = total_ - off < per ? total_ - off : per;
    cbs_[i] = {ti,
               src_inc ? from + off : from,
               dst_inc ? to + off : to,
               len,
               0,
               i + 1 < cb_count_ ? cb_bus_ + (i + 1) * 32u : 0u,
               {}};
  }
  if constexpr (Interrupts)
    cbs_[cb_count_ - 1].ti |= dma_regs::ti_inten;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
bool dma_channel<B, Domain, Clock, Depth, Interrupts>::start_next() noexcept {
  io::op_id id{};
  slot* next = q_.front(id);
  if (next == nullptr)
    return false;
  q_.pop();
  active_ = next;
  active_id_ = id;
  stop_requested_ = false;
  const detail::dma_params& params = next->payload.p;
  // The memory ends, mapped for the way the bytes go.
  const bool src_mem = params.kind != detail::dma_kind::from_peripheral;
  src_dir_ = src_mem ? dir::to_device : dir::from_device;
  const auto a = domain_->map(next->buffer, src_dir_);
  if (!fits(a, machine::dma_range(next->buffer).size())) {
    if (a)
      domain_->unmap(next->buffer, src_dir_);
    return refuse();
  }
  mapped_first_ = true;
  std::uint32_t from = 0, to = 0;
  if (params.kind == detail::dma_kind::copy) {
    const auto b = domain_->map(next->payload.second, dir::from_device);
    if (!fits(b, machine::dma_range(next->payload.second).size())) {
      if (b)
        domain_->unmap(next->payload.second, dir::from_device);
      unmap_all();
      return refuse();
    }
    mapped_second_ = true;
    from = static_cast<std::uint32_t>(a->value);
    to = static_cast<std::uint32_t>(b->value);
  } else if (params.kind == detail::dma_kind::to_peripheral) {
    from = static_cast<std::uint32_t>(a->value);
    to = static_cast<std::uint32_t>(params.peripheral.address.value);
  } else {
    from = static_cast<std::uint32_t>(params.peripheral.address.value);
    to = static_cast<std::uint32_t>(a->value);
  }
  total_ = next->buffer.size();
  write_blocks(params, from, to);
  // The blocks as written reach memory before the engine reads them: mapped to_device
  // (a non-coherent domain cleans them) for as long as the transfer runs.
  const std::span<std::byte> cb_bytes = std::as_writable_bytes(cbs_.first(cb_count_));
  cb_lease_ = vtr::lease::borrow(cb_bytes);
  cb_lease_.append(static_cast<std::uint32_t>(cb_bytes.size()));
  const auto c = domain_->map(cb_lease_, dir::to_device);
  if (!c || c->value != cb_bus_) { // the same memory init() mapped: cannot differ
    if (c)
      domain_->unmap(cb_lease_, dir::to_device);
    cb_lease_.reset();
    unmap_all();
    return refuse();
  }
  const std::uint64_t ns = std::uint64_t{total_} * 1'000'000'000ull /
                           (cfg_.min_bytes_per_second ? cfg_.min_bytes_per_second : 1);
  deadline_ = clock_->now() + time::nanoseconds(static_cast<std::int64_t>(ns)) + cfg_.slack;
  engine_.start(cb_bus_,
                (std::uint32_t{cfg_.priority & 15u} << dma_regs::cs_priority_shift) |
                    (std::uint32_t{cfg_.panic_priority & 15u} << dma_regs::cs_panic_shift));
  return true;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
bool dma_channel<B, Domain, Clock, Depth, Interrupts>::refuse() noexcept {
  ++unaddressable_;
  return complete(0, dma_error::unaddressable);
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
void dma_channel<B, Domain, Clock, Depth, Interrupts>::unmap_all() noexcept {
  barrier::dma_rmb(); // the channel's status before what it wrote (decision 0095)
  if (cb_lease_) {
    domain_->unmap(cb_lease_, dir::to_device);
    cb_lease_.reset();
  }
  if (mapped_second_)
    domain_->unmap(active_->payload.second, dir::from_device);
  if (mapped_first_)
    domain_->unmap(active_->buffer, src_dir_);
  mapped_first_ = mapped_second_ = false;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
std::uint32_t dma_channel<B, Domain, Clock, Depth, Interrupts>::moved() noexcept {
  const std::uint32_t at = engine_.rd(dma_regs::conblk_ad);
  if (at == 0)
    return total_;
  const std::uint32_t per = per_block();
  const std::uint32_t i = (at - cb_bus_) / 32u;
  if (at < cb_bus_ || i >= cb_count_)
    return 0;
  const std::uint32_t left = engine_.rd(dma_regs::txfr_len) & (lite() ? 0xffffu : 0x3fffffffu);
  const std::uint32_t len = cbs_[i].txfr_len;
  return i * per + (left <= len ? len - left : 0);
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
bool dma_channel<B, Domain, Clock, Depth, Interrupts>::step() noexcept {
  const std::uint32_t cs = engine_.rd(dma_regs::cs);
  if ((cs & dma_regs::cs_error) != 0) {
    ++faults_;
    const std::uint32_t moved_bytes = moved();
    engine_.clear_errors();
    return stop_with(moved_bytes, dma_error::fault);
  }
  // In a chain END is set by the first block, and the channel may clear ACTIVE while the
  // last write is still on its way (the manual, CS bit 28): then it is not done, and only
  // the bound below ends the wait.
  if ((cs & dma_regs::cs_end) != 0 &&
      (cs & (dma_regs::cs_active | dma_regs::cs_waiting_writes)) == 0) {
    engine_.acknowledge();
    unmap_all();
    return complete(total_, dma_error{});
  }
  if (stop_requested_ || clock_->now() >= deadline_) {
    const bool canceled = stop_requested_;
    if (!canceled)
      ++timeouts_;
    engine_.pause(); // TXFR_LEN and CONBLK_AD hold still
    const std::uint32_t moved_bytes = moved();
    return stop_with(moved_bytes, canceled ? dma_error::canceled : dma_error::timeout);
  }
  return false;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
bool dma_channel<B, Domain, Clock, Depth, Interrupts>::stop_with(std::uint32_t transferred,
                                                                 dma_error why) noexcept {
  if (engine_.stop()) {
    unmap_all();
    return complete(transferred, why);
  }
  ++stuck_writes_;
  wedged_ = true;
  deadline_ = clock_->now() + dma_wedged_recheck;
  active_->payload.transferred = transferred;
  if (auto h =
          q_.table().complete_retained(active_id_, -static_cast<std::int64_t>(dma_error::fault)))
    h.resume();
  return true;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
bool dma_channel<B, Domain, Clock, Depth, Interrupts>::release_quarantined() noexcept {
  if (!engine_.drained()) {
    deadline_ = clock_->now() + dma_wedged_recheck;
    return false;
  }
  wedged_ = false;
  unmap_all();
  active_ = nullptr;
  q_.complete(active_id_, 0); // the slot's terminal completion: nobody waits for it
  return true;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
bool dma_channel<B, Domain, Clock, Depth, Interrupts>::fail_next() noexcept {
  io::op_id id{};
  if (q_.front(id) == nullptr)
    return false;
  q_.pop();
  q_.complete(id, -static_cast<std::int64_t>(dma_error::fault));
  return true;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, std::size_t Depth,
          bool Interrupts>
bool dma_channel<B, Domain, Clock, Depth, Interrupts>::complete(std::uint32_t transferred,
                                                                dma_error e) noexcept {
  slot* s = std::exchange(active_, nullptr);
  s->payload.transferred = transferred;
  // An abandoned slot is released here, and its payload (the destination) with it.
  q_.complete(active_id_, e == dma_error{} ? 0 : -static_cast<std::int64_t>(e));
  return true;
}

} // namespace vtr::bcm2835

// The bodies of pl011_dma.hpp's functions. Their declarations and contracts are in
// `../pl011_dma.hpp`, which includes this file at its end; included first, it includes
// pl011_dma.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/bcm2835/pl011_dma.hpp> // IWYU pragma: keep

namespace vtr::bcm2835 {

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
bool pl011_dma<B, Domain, Clock, Interrupts>::usable(const vtr::lease& memory) noexcept {
  const auto all = machine::dma_range(memory);
  return (reinterpret_cast<std::uintptr_t>(all.data()) & (dma_line_bytes - 1)) == 0 &&
         all.size() % dma_line_bytes == 0 && all.size() >= 2 * dma_line_bytes &&
         all.size() <= dma_lite_max + 4 - dma_line_bytes;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
pl011_dma<B, Domain, Clock, Interrupts>::pl011_dma(B uart, B dma, Domain& domain, Clock& clock,
                                                   vtr::lease ring, vtr::lease staging,
                                                   const pl011_dma_config& config)
    : uart_(uart), regs_(uart), domain_(&domain), clock_(&clock), config_(config),
      ring_(std::move(ring)), staging_(std::move(staging)), tx_(dma, config.tx_channel),
      rx_(dma, config.rx_channel) {
  if (config.tx_channel == config.rx_channel || config.tx_channel >= dma_legacy_channels ||
      config.rx_channel >= dma_legacy_channels || config.poll_every <= time::duration::zero() ||
      !usable(ring_) || !usable(staging_))
    raise<invalid_argument>(error::bad_config);
  if ((config.channel_mask >> config.tx_channel & 1u) == 0 ||
      (config.channel_mask >> config.rx_channel & 1u) == 0)
    raise<state_conflict>(error::in_use);
  const auto words = [](const vtr::lease& memory) {
    const auto all = machine::dma_range(memory);
    return line(reinterpret_cast<std::uint32_t*>(all.data()), all.size() / 4);
  };
  ring_words_ = words(ring_);
  blocks_ = words(staging_).first(line_words);
  tx_words_ = words(staging_).subspan(line_words);
  const auto ring_bytes = machine::dma_range(ring_), staging_bytes = machine::dma_range(staging_);
  const auto ring_at = domain.map_static(ring_bytes), staging_at = domain.map_static(staging_bytes);
  constexpr std::uint64_t reach = 0x1'0000'0000ull;
  const bool reached = ring_at && staging_at && ring_at->value + ring_bytes.size() <= reach &&
                       staging_at->value + staging_bytes.size() <= reach;
  if (!reached || !tx_.claim() || !rx_.claim()) {
    if (ring_at)
      domain.unmap_static(ring_bytes);
    if (staging_at)
      domain.unmap_static(staging_bytes);
    if (!reached)
      raise<invalid_argument>(error::bad_config);
    raise<io_failure>(error::stuck);
  }
  ring_bus_ = static_cast<std::uint32_t>(ring_at->value);
  staging_bus_ = static_cast<std::uint32_t>(staging_at->value);
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
pl011_dma<B, Domain, Clock, Interrupts>::~pl011_dma() {
  if (open_)
    close();
  const auto end = [this](bool stuck, dma_engine<B>& engine, vtr::lease& memory) {
    if (stuck && !engine.drained())
      (void)memory.detach();
    else
      domain_->unmap_static(machine::dma_range(memory));
  };
  end(rx_wedged_, rx_, ring_);
  end(tx_wedged_, tx_, staging_);
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
bool pl011_dma<B, Domain, Clock, Interrupts>::open(std::uint64_t clock_hz, std::uint32_t baud,
                                                   bool loopback) noexcept {
  if (open_)
    close();
  if (!uart_.open(clock_hz, baud, loopback)) // leaves the receive interrupts on: asleep
    return false;
  char_ns_ = 10'000'000'000ll / baud;
  open_ = true;
  awake_ = full_ = settling_ = false;
  rx_due_ = time::instant::max();
  request(arm::pl011::dma_tx);
  if (rx_wedged_)
    rx_due_ = clock_->now();
  else
    start_ring();
  return true;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
void pl011_dma<B, Domain, Clock, Interrupts>::close() noexcept {
  if (open_) {
    open_ = false;
    request(0);
    if (tx_count_ != 0) {
      tx_wedged_ = !tx_.stop();
      stats_.stuck_writes += tx_wedged_ ? 1 : 0;
      if (!tx_wedged_)
        take(tx_words_.first(std::exchange(tx_count_, 0)), direction::to_device);
    }
    if (!rx_wedged_) {
      rx_wedged_ = !rx_.stop();
      stats_.stuck_writes += rx_wedged_ ? 1 : 0;
      if (!rx_wedged_)
        take(ring_words_, direction::both);
    }
  }
  uart_.close();
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
time::instant pl011_dma<B, Domain, Clock, Interrupts>::next_due() const noexcept {
  if (!open_)
    return time::instant::max();
  return tx_count_ != 0 && tx_due_ < rx_due_ ? tx_due_ : rx_due_;
}

// The engine reads a block from memory: written, then cleaned.
template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
void pl011_dma<B, Domain, Clock, Interrupts>::write_block(unsigned index,
                                                          const dma_cb& block) noexcept {
  constexpr std::size_t words = sizeof(dma_cb) / 4;
  const line at = blocks_.subspan(index * words, words);
  take(at, direction::to_device);
  const std::array<std::uint32_t, words> fields{block.ti,       block.source_ad, block.dest_ad,
                                                block.txfr_len, block.stride,    block.nextconbk};
  for (std::size_t i = 0; i < words; ++i)
    at[i] = fields[i];
  give(at, direction::to_device);
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
template <class In, class Out>
arm::pl011::events pl011_dma<B, Domain, Clock, Interrupts>::service(In& in, Out& out) noexcept {
  arm::pl011::events seen;
  const std::uint32_t status = regs_.template read<arm::pl011::ris>().raw();
  if ((status & arm::pl011::int_oe) != 0)
    ++seen.overruns;
  regs_.template write<arm::pl011::icr>(status & arm::pl011::int_receive);
  const time::instant now = clock_->now();
  if (open_ && ring_ready(now)) {
    if (lapped()) {
      ++stats_.laps;
      ++seen.overruns;
      restart_ring();
    }
    if (!rx_wedged_)
      pace(scan(in, seen) != 0, now);
  }
  seen.sent = send(out);
  return seen;
}

// --- receive ------------------------------------------------------------------------------------

// The whole ring unwritten and the engine's, from its first word.
template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
void pl011_dma<B, Domain, Clock, Interrupts>::start_ring() noexcept {
  for (std::uint32_t& word : ring_words_)
    word = rx_unwritten;
  give(ring_words_, direction::both);
  read_ = 0;
  const std::uint32_t block = staging_bus_ + sizeof(dma_cb);
  write_block(1, {.ti = dma_regs::ti_wait_resp | dma_regs::ti_dest_inc | dma_regs::ti_src_dreq |
                        std::uint32_t{config_.rx_dreq} << dma_regs::ti_permap_shift,
                  .source_ad = static_cast<std::uint32_t>(config_.data.value),
                  .dest_ad = ring_bus_,
                  .txfr_len = static_cast<std::uint32_t>(ring_words_.size_bytes()),
                  .nextconbk = block});
  rx_.start(block, std::uint32_t{config_.rx_priority & 15u} << dma_regs::cs_priority_shift);
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
void pl011_dma<B, Domain, Clock, Interrupts>::restart_ring() noexcept {
  const std::uint32_t requests = requests_;
  request(requests & ~arm::pl011::dma_rx);
  if (!rx_.stop()) {
    ++stats_.stuck_writes;
    rx_wedged_ = true;
    awake_ = settling_ = false;
    rx_due_ = clock_->now() + pl011_wedged_recheck;
    regs_.template write<arm::pl011::imsc>(0);
    return;
  }
  take(ring_words_, direction::both);
  start_ring();
  request(requests);
}

// Whether the ring runs: a wedged one is started again once its writes have landed, one the
// engine gave up at once.
template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
bool pl011_dma<B, Domain, Clock, Interrupts>::ring_ready(time::instant now) noexcept {
  if (rx_wedged_) {
    if (!rx_.drained()) {
      rx_due_ = now + pl011_wedged_recheck;
      return false;
    }
    rx_wedged_ = false;
    take(ring_words_, direction::both);
    start_ring();
    rx_due_ = time::instant::max();
    if (!full_)
      sleep();
  } else if ((rx_.rd(dma_regs::cs) & dma_regs::cs_error) != 0) {
    ++stats_.faults;
    rx_.clear_errors();
    restart_ring();
  }
  return !rx_wedged_;
}

// Whether the engine has written the line before the one being read: the last before it
// overwrites what nobody has read.
template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
bool pl011_dma<B, Domain, Clock, Interrupts>::lapped() noexcept {
  const std::size_t lines = ring_words_.size() / line_words;
  const line last = ring_line((read_ / line_words + lines - 1) % lines);
  take(last, direction::both);
  const std::uint32_t word = *static_cast<const volatile std::uint32_t*>(&last.back());
  give(last, direction::both);
  return word != rx_unwritten;
}

// Hands the characters that have arrived to `in`, as arm::pl011::uart::service does: mirrored
// in `hal/arm/include/vtr/arm/pl011.hpp`, change both. Returns how many words it took.
template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
template <class In>
unsigned pl011_dma<B, Domain, Clock, Interrupts>::scan(In& in, arm::pl011::events& seen) noexcept {
  unsigned took = 0;
  while (took < ring_words_.size()) {
    const line part = ring_line(read_ / line_words);
    std::size_t at = read_ % line_words;
    take(part, direction::both);
    for (; at < line_words; ++at) {
      const std::uint32_t word = *static_cast<const volatile std::uint32_t*>(&part[at]);
      full_ = word != rx_unwritten && !in.room();
      if (word == rx_unwritten || full_)
        break;
      ++took;
      if ((word & arm::pl011::dr_be) != 0) {
        ++seen.breaks;
        in.mark_break();
      } else if ((word & (arm::pl011::dr_fe | arm::pl011::dr_pe)) != 0) {
        ++seen.errors;
      } else {
        in.put(static_cast<std::uint8_t>(word));
        ++seen.received;
      }
    }
    const bool whole = at == line_words;
    read_ = read_ / line_words * line_words + at;
    if (whole) {
      for (std::uint32_t& word : part)
        word = rx_unwritten;
      read_ %= ring_words_.size();
    }
    give(part, direction::both); // a line still being filled is not dirty: nothing goes back
    if (!whole)
      return took;
  }
  seen.rx_left = true;
  return took;
}

// Who watches the line from here, and when poll() is due for it.
template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
void pl011_dma<B, Domain, Clock, Interrupts>::pace(bool took, time::instant now) noexcept {
  if (took)
    heard_ = now;
  if (full_) {
    request(requests_ & ~arm::pl011::dma_rx);
    regs_.template write<arm::pl011::imsc>(0);
    awake_ = settling_ = false;
    rx_due_ = time::instant::max();
  } else if (!awake_ && !regs_.template get<arm::pl011::rxfe>()) {
    ++stats_.wakes;
    regs_.template write<arm::pl011::imsc>(0);
    request(requests_ | arm::pl011::dma_rx);
    awake_ = true;
    settling_ = false;
    heard_ = now;
    rx_due_ = now + config_.poll_every;
  } else if (awake_) {
    if (now - heard_ >= config_.poll_every + time::nanoseconds(4 * char_ns_)) {
      sleep();
      settling_ = true; // a word the engine had asked for may still land: one more poll
    }
    rx_due_ = now + config_.poll_every;
  } else if (settling_ && now >= rx_due_) {
    settling_ = false;
    rx_due_ = time::instant::max();
  }
}

// The UART's interrupts watch the line.
template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
void pl011_dma<B, Domain, Clock, Interrupts>::sleep() noexcept {
  request(requests_ & ~arm::pl011::dma_rx);
  regs_.template write<arm::pl011::imsc>(arm::pl011::int_receive);
  awake_ = false;
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
void pl011_dma<B, Domain, Clock, Interrupts>::room_again() noexcept {
  if (std::exchange(full_, false) && open_ && !rx_wedged_)
    sleep();
}

// --- transmit -----------------------------------------------------------------------------------

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
template <class Out>
unsigned pl011_dma<B, Domain, Clock, Interrupts>::send(Out& out) noexcept {
  finish_tx();
  if (!open_ || tx_count_ != 0)
    return 0;
  std::size_t count = 0;
  std::uint8_t byte = 0;
  while (count < tx_words_.size() && out.get(byte))
    tx_words_[count++] = byte;
  if (count == 0)
    return 0;
  tx_count_ = count;
  give(tx_words_.first(count), direction::to_device);
  write_block(0, {.ti = dma_regs::ti_wait_resp | dma_regs::ti_src_inc | dma_regs::ti_dest_dreq |
                        (Interrupts ? dma_regs::ti_inten : 0u) |
                        std::uint32_t{config_.tx_dreq} << dma_regs::ti_permap_shift,
                  .source_ad = staging_bus_ + static_cast<std::uint32_t>(dma_line_bytes),
                  .dest_ad = static_cast<std::uint32_t>(config_.data.value),
                  .txfr_len = static_cast<std::uint32_t>(4 * count)});
  tx_due_ = clock_->now() + time::nanoseconds(static_cast<std::int64_t>(count) * char_ns_);
  tx_.start(staging_bus_, 0);
  return static_cast<unsigned>(count);
}

// Takes the staging words back once the engine is done with them.
template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
void pl011_dma<B, Domain, Clock, Interrupts>::finish_tx() noexcept {
  if (tx_count_ == 0)
    return;
  const std::uint32_t status = tx_.rd(dma_regs::cs);
  if (tx_wedged_) {
    tx_wedged_ = !tx_.drained();
  } else if ((status & dma_regs::cs_error) != 0) {
    ++stats_.faults;
    tx_.clear_errors();
    tx_wedged_ = !tx_.stop();
    stats_.stuck_writes += tx_wedged_ ? 1 : 0;
  } else if ((status & dma_regs::cs_end) != 0 && (status & dma_regs::cs_active) == 0) {
    tx_.acknowledge();
  } else {
    const time::instant now = clock_->now();
    if (now >= tx_due_)
      tx_due_ = now + config_.poll_every;
    return;
  }
  if (tx_wedged_)
    tx_due_ = clock_->now() + pl011_wedged_recheck;
  else
    take(tx_words_.first(std::exchange(tx_count_, 0)), direction::to_device);
}

template <regs::bus B, machine::dma_domain Domain, time::clock Clock, bool Interrupts>
bool pl011_dma<B, Domain, Clock, Interrupts>::drained() noexcept {
  finish_tx();
  return tx_count_ == 0 && uart_.drained();
}

} // namespace vtr::bcm2835

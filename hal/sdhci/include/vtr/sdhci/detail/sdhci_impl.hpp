// The bodies of sdhci::host's operations: init, the clock and bus width, poll and its
// request steps, the line resets. Their declarations and contracts are in
// `../sdhci.hpp`, which includes this file at its end; included first, it includes
// sdhci.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/sdhci/sdhci.hpp> // IWYU pragma: keep

namespace vtr::sdhci {

template <regs::bus B>
std::expected<void, init_error> host<B>::init(B bus, time::clock_ref clock, options o) noexcept {
  shutdown();
  r_ = regs::block<B>(bus);
  clock_ = clock;
  o_ = o;
  version_ = (r_.template read<reg::version>().raw() >> bits::version_shift) & bits::version_mask;
  const std::uint32_t caps = r_.template read<reg::capabilities>().raw();
  if (!reset(bits::reset_all))
    return std::unexpected(init_error::reset_timeout);
  if constexpr (takes_dma) {
    dma_.after_reset();
    dma_.attach(bus.domain, bus.table, (caps & bits::cap_adma2) != 0);
  }
  base_hz_ = o.base_clock_hz;
  if (base_hz_ == 0) {
    const std::uint32_t mask =
        version_ >= bits::spec_v3 ? bits::cap_base_clock_mask_v3 : bits::cap_base_clock_mask_v2;
    base_hz_ = ((caps >> bits::cap_base_clock_shift) & mask) * 1'000'000;
  }
  if (base_hz_ == 0)
    return std::unexpected(init_error::no_clock);
  if (!(caps & bits::cap_volt_33) && o.base_clock_hz == 0)
    return std::unexpected(init_error::unsupported);
  // 3.3 V, then power on (3.3: the voltage is selected before the power bit is set).
  std::uint32_t hc = r_.template read<reg::host_control>().raw() & 0xff;
  hc &= ~(bits::hc_dma_mask | bits::hc_4bit | bits::hc_high_speed);
  if constexpr (takes_dma)
    hc |= (caps & bits::cap_adma2) != 0 ? bits::hc_dma_adma2 : 0u; // used by tm_dma_enable
  write_slowly<reg::host_control>(hc | bits::pc_volt_33);
  write_slowly<reg::host_control>(hc | bits::pc_volt_33 | bits::pc_power_on);
  r_.template write<reg::interrupt_status>(0xffffffffu); // clear what is pending
  r_.template write<reg::interrupt_enable>(bits::int_used);
  r_.template write<reg::signal_enable>(bits::int_used);
  ready_ = true;
  if (!set_clock(400'000))
    return std::unexpected(init_error::reset_timeout);
  return {};
}

template <regs::bus B>
io::result<std::uint32_t> host<B>::set_clock(std::uint32_t hz) noexcept {
  if (!ready_ || hz == 0)
    return std::unexpected(io::error::invalid_argument);
  std::uint32_t n = 0, actual = base_hz_;
  if (hz < base_hz_) {
    if (version_ >= bits::spec_v3) {
      n = (base_hz_ + 2 * hz - 1) / (2 * hz);
      n = std::min<std::uint32_t>(n, 0x3ff);
    } else {
      n = 1;
      while (n < 128 && base_hz_ / (2 * n) > hz)
        n <<= 1;
    }
    actual = base_hz_ / (2 * n);
  }
  std::uint32_t cc = r_.template read<reg::clock_control>().raw() & 0x00ff'0000; // timeout
  write_slowly<reg::clock_control>(cc); // SD clock off while it changes
  cc |= ((n & 0xff) << bits::cc_divider_lo_shift) | (((n >> 8) & 3) << bits::cc_divider_hi_shift);
  cc |= bits::cc_internal_enable;
  cc = (cc & ~(0xfu << bits::timeout_shift)) | (0xeu << bits::timeout_shift);
  write_slowly<reg::clock_control>(cc);
  bool stable = false;
  for (std::uint32_t i = 0; i < reset_polls && !stable; ++i)
    stable = (r_.template read<reg::clock_control>().raw() & bits::cc_internal_stable) != 0;
  if (!stable) {
    ++stats_.reset_timeouts;
    return std::unexpected(io::error::io_failure);
  }
  clock_hz_ = actual; // what the next write waits for
  write_slowly<reg::clock_control>(cc | bits::cc_sd_enable);
  return actual;
}

template <regs::bus B>
io::result<void> host<B>::set_bus_width(std::uint8_t width) noexcept {
  if (!ready_ || (width != 1 && width != 4))
    return std::unexpected(io::error::invalid_argument);
  std::uint32_t hc = r_.template read<reg::host_control>().raw() & 0x0000'ffff;
  hc = width == 4 ? (hc | bits::hc_4bit) : (hc & ~bits::hc_4bit);
  write_slowly<reg::host_control>(hc);
  return {};
}

template <regs::bus B>
io::result<void> host<B>::set_high_speed(bool on) noexcept {
  if (!ready_)
    return std::unexpected(io::error::invalid_argument);
  const std::uint32_t cc = r_.template read<reg::clock_control>().raw() & 0x00ff'ffff;
  write_slowly<reg::clock_control>(cc & ~bits::cc_sd_enable);
  std::uint32_t hc = r_.template read<reg::host_control>().raw() & 0x0000'ffff;
  hc = on ? (hc | bits::hc_high_speed) : (hc & ~bits::hc_high_speed);
  write_slowly<reg::host_control>(hc);
  return {};
}

template <regs::bus B>
bool host<B>::poll() noexcept {
  if (!ready_) // not running: what was submitted since is refused
    return close_all(nullptr);
  bool any = false;
  if constexpr (takes_sdio) {
    if (r_.template read<reg::interrupt_status>().raw() & bits::int_card)
      any = call_card_waiter();
  }
  const std::uint32_t ev = r_.template read<reg::interrupt_status>().raw() &
                           (bits::int_card_insert | bits::int_card_remove);
  if (ev) {
    r_.template write<reg::interrupt_status>(ev);
    removed_ = (ev & bits::int_card_remove) != 0;
    any = true;
  }
  for (int round = 0; round < 64; ++round) {
    if (cur_ == nullptr && !start_next())
      break;
    if (!step())
      break;
    any = true;
    if constexpr (takes_dma) {
      if (!ready_) // its DMA did not stop: what is queued is refused by the next poll()
        return true;
    }
  }
  if (cur_ == nullptr) {
    const std::uint32_t st = r_.template read<reg::interrupt_status>().raw() & bits::int_used;
    if (st) {
      r_.template write<reg::interrupt_status>(st);
      ++stats_.stray;
      any = true;
    }
  }
  return any;
}

template <regs::bus B>
void host<B>::arm_card_interrupt(void (*fn)(void*) noexcept, void* context) noexcept
  requires takes_sdio
{
  card_waiter_ = {fn, context};
  if (!ready_)
    return;
  r_.template write<reg::interrupt_enable>(bits::int_used | bits::int_card);
  r_.template write<reg::signal_enable>(bits::int_used | bits::int_card);
}

template <regs::bus B>
void host<B>::disarm_card_interrupt() noexcept
  requires takes_sdio
{
  if (std::exchange(card_waiter_, {}).fn == nullptr || !ready_)
    return;
  r_.template write<reg::signal_enable>(bits::int_used);
  r_.template write<reg::interrupt_enable>(bits::int_used); // the flag goes with it (2.2.19)
}

template <regs::bus B>
bool host<B>::call_card_waiter() noexcept
  requires takes_sdio
{
  const card_waiter waiter = card_waiter_;
  if (waiter.fn == nullptr)
    return false;
  disarm_card_interrupt();
  waiter.fn(waiter.context);
  return true;
}

template <regs::bus B>
void host<B>::shutdown() noexcept {
  if (!ready_) {
    if constexpr (takes_sdio)
      (void)call_card_waiter();
    return;
  }
  if (cur_ != nullptr) {
    const bool stopped = reset(bits::reset_cmd | bits::reset_dat);
    if constexpr (takes_dma)
      stop_dma(stopped);
    else
      (void)stopped;
  }
  r_.template write<reg::signal_enable>(0);
  write_slowly<reg::clock_control>(0);
  ready_ = false;
  (void)close_all(std::exchange(cur_, nullptr));
}

template <regs::bus B>
bool host<B>::close_all(sd::request* running) noexcept {
  intrusive_list<sd::request> closed;
  if (running != nullptr)
    closed.push_back(*running);
  while (sd::request* r = q_.pop_front())
    closed.push_back(*r);
  bool any = false;
  if constexpr (takes_sdio)
    any = call_card_waiter();
  while (sd::request* r = closed.pop_front()) {
    r->status = std::unexpected(io::error::closed);
    r->on_complete(*r);
    any = true;
  }
  return any;
}

template <regs::bus B>
bool host<B>::start_next() noexcept {
  sd::request* r = q_.pop_front();
  if (r == nullptr)
    return false;
  cur_ = r;
  phase_ = phase::inhibit;
  waiting_ = false;
  moved_ = 0;
  return true;
}

template <regs::bus B>
bool host<B>::step() noexcept {
  sd::request& r = *cur_;
  if (r.token.requested()) {
    ++stats_.cancels;
    if (phase_ != phase::inhibit)
      line_reset(r.data != sd::data_direction::none);
    finish(std::unexpected(io::error::canceled));
    return true;
  }
  if (phase_ == phase::inhibit)
    return issue(r);
  const std::uint32_t st = r_.template read<reg::interrupt_status>().raw();
  if (st & bits::err_all) {
    if constexpr (takes_sdio) { // the data failed before poll() saw the answer: keep that
      if (phase_ == phase::command && (st & bits::int_cmd_complete) && !(st & bits::err_cmd))
        read_response(r);
    }
    if constexpr (takes_dma) {
      if (st & bits::err_adma) {
        ++dma_.stats.errors;
        dma_.stats.last_error = r_.template read<reg::adma_error>().raw();
      }
    }
    r_.template write<reg::interrupt_status>(
        st &
        (bits::err_all | bits::int_error | bits::int_cmd_complete | bits::int_transfer_complete));
    line_reset(r.data != sd::data_direction::none);
    finish(std::unexpected(map_error(st)));
    return true;
  }
  if (removed_ && !card_present()) { // poll() saw Card Removal
    ++stats_.removals;
    line_reset(true);
    finish(std::unexpected(io::error::not_connected));
    return true;
  }
  switch (phase_) {
  case phase::command:
    if (!(st & bits::int_cmd_complete))
      return false;
    r_.template write<reg::interrupt_status>(bits::int_cmd_complete);
    read_response(r);
    if constexpr (takes_sdio) {
      if (r.cmd.index == bits::sdio_transfer && (r.response[0] & bits::sdio_failures) != 0) {
        line_reset(true); // the card sends and takes no data, which the controller waits for
        finish(std::unexpected(io::error::io_failure));
        return true;
      }
    }
    if (r.data != sd::data_direction::none)
      phase_ = phase::data;
    else if (r.cmd.response == sd::response_type::r1b)
      phase_ = phase::busy;
    else
      finish({});
    return true;
  case phase::data:
    if constexpr (takes_dma) {
      if (dma_.running())
        return dma_step(r, st);
    }
    if (r.data == sd::data_direction::read && (st & bits::int_buffer_read) && moved_ < r.blocks) {
      r_.template write<reg::interrupt_status>(bits::int_buffer_read);
      auto out = r.buffer.append(r.block_size);
      for (std::uint32_t i = 0; i < r.block_size; i += 4) {
        const std::uint32_t w = r_.template read<reg::data>().raw();
        if constexpr (takes_sdio)
          std::memcpy(out.data() + i, &w, std::min<std::uint32_t>(r.block_size - i, 4));
        else
          std::memcpy(out.data() + i, &w, 4);
      }
      ++moved_;
      ++stats_.data_blocks;
      return true;
    }
    if (r.data == sd::data_direction::write && (st & bits::int_buffer_write) && moved_ < r.blocks) {
      r_.template write<reg::interrupt_status>(bits::int_buffer_write);
      const std::byte* in = r.buffer.bytes().data() + std::size_t{moved_} * r.block_size;
      for (std::uint32_t i = 0; i < r.block_size; i += 4) {
        std::uint32_t w;
        if constexpr (takes_sdio) {
          w = 0;
          std::memcpy(&w, in + i, std::min<std::uint32_t>(r.block_size - i, 4));
        } else {
          std::memcpy(&w, in + i, 4);
        }
        r_.template write<reg::data>(w);
      }
      ++moved_;
      ++stats_.data_blocks;
      return true;
    }
    if (st & bits::int_transfer_complete) {
      r_.template write<reg::interrupt_status>(bits::int_transfer_complete);
      if (moved_ != r.blocks) { // the controller ended early and said nothing else
        line_reset(true);
        ++stats_.data_errors;
        finish(std::unexpected(io::error::io_failure));
      } else {
        finish({});
      }
      return true;
    }
    if (st & (bits::int_buffer_read | bits::int_buffer_write)) { // a block past the count
      r_.template write<reg::interrupt_status>(st &
                                               (bits::int_buffer_read | bits::int_buffer_write));
      ++stats_.stray;
      return true;
    }
    return false;
  case phase::busy:
    if (!(st & bits::int_transfer_complete))
      return false;
    r_.template write<reg::interrupt_status>(bits::int_transfer_complete);
    finish({});
    return true;
  case phase::inhibit:
    break;
  }
  return false;
}

template <regs::bus B>
bool host<B>::issue(sd::request& r) noexcept {
  if (!card_present()) {
    ++stats_.removals;
    finish(std::unexpected(io::error::not_connected));
    return true;
  }
  const bool has_data = r.data != sd::data_direction::none;
  const std::uint64_t bytes = sd::data_bytes(r);
  if (has_data && (r.blocks == 0 || r.blocks > 0xffff || r.block_size == 0 || r.block_size > 2048 ||
                   (!takes_sdio && r.block_size % 4 != 0) ||
                   (r.data == sd::data_direction::read && r.buffer.tailroom() < bytes) ||
                   (r.data == sd::data_direction::write && r.buffer.size() != bytes))) {
    finish(std::unexpected(io::error::invalid_argument));
    return true;
  }
  const bool busy = r.cmd.response == sd::response_type::r1b;
  const std::uint32_t need = bits::ps_cmd_inhibit | (has_data || busy ? bits::ps_dat_inhibit : 0u);
  if (r_.template read<reg::present>().raw() & need) {
    const time::instant now = clock_.now();
    if (!waiting_) {
      waiting_ = true;
      inhibit_since_ = now;
    } else if (now - inhibit_since_ >= inhibit_limit) {
      ++stats_.inhibit_timeouts;
      line_reset(true);
      finish(std::unexpected(io::error::io_failure));
      return true;
    }
    return false;
  }
  // Stale status from an earlier request must not end this one.
  r_.template write<reg::interrupt_status>(bits::int_cmd_complete | bits::int_transfer_complete |
                                           bits::int_buffer_read | bits::int_buffer_write |
                                           bits::err_all);
  std::uint32_t c = std::uint32_t{r.cmd.index} << bits::cmd_index_shift;
  switch (r.cmd.response) {
  case sd::response_type::none:
    c |= bits::cmd_resp_none;
    break;
  case sd::response_type::r2:
    c |= bits::cmd_resp_136 | bits::cmd_crc_check;
    break;
  case sd::response_type::r3: // no CRC, no index (4.9.4)
    c |= bits::cmd_resp_48;
    break;
  case sd::response_type::r1b:
    c |= bits::cmd_resp_48_busy | bits::cmd_crc_check | bits::cmd_index_check;
    break;
  default:
    c |= bits::cmd_resp_48 | bits::cmd_crc_check | bits::cmd_index_check;
    break;
  }
  if (has_data) {
    c |= bits::cmd_data_present | bits::tm_block_count_enable;
    if (r.data == sd::data_direction::read)
      c |= bits::tm_read;
    if (r.blocks > 1)
      c |= bits::tm_multi_block;
    r_.template write<reg::block>((r.blocks << 16) | r.block_size);
    if constexpr (takes_dma)
      c |= start_dma(r);
  }
  r_.template write<reg::argument>(r.cmd.argument);
  r_.template write<reg::command>(c); // starts the command
  ++stats_.commands;
  phase_ = phase::command;
  return true;
}

template <regs::bus B>
void host<B>::read_response(sd::request& r) noexcept {
  const std::uint32_t w0 = r_.template read<reg::response0>().raw();
  if (r.cmd.response == sd::response_type::none) {
    r.response = {};
    return;
  }
  if (r.cmd.response != sd::response_type::r2) {
    r.response = {w0, 0, 0, 0};
    return;
  }
  const std::uint32_t w1 = r_.template read<reg::response1>().raw();
  const std::uint32_t w2 = r_.template read<reg::response2>().raw();
  const std::uint32_t w3 = r_.template read<reg::response3>().raw();
  r.response = {w0 << 8, (w1 << 8) | (w0 >> 24), (w2 << 8) | (w1 >> 24), (w3 << 8) | (w2 >> 24)};
}

template <regs::bus B>
io::error host<B>::map_error(std::uint32_t st) noexcept {
  if (st & bits::err_cmd_timeout) {
    ++stats_.command_timeouts;
    return io::error::timed_out;
  }
  if (st & bits::err_cmd) {
    ++stats_.command_errors;
    return io::error::io_failure;
  }
  if (st & bits::err_data_timeout) {
    ++stats_.data_timeouts;
    return io::error::timed_out;
  }
  if (st & bits::err_data) {
    ++stats_.data_errors;
    return io::error::io_failure;
  }
  ++stats_.other_errors;
  return io::error::io_failure;
}

template <regs::bus B>
void host<B>::line_reset(bool dat) noexcept {
  ++stats_.line_resets;
  const bool stopped = reset(bits::reset_cmd | (dat ? bits::reset_dat : 0u));
  if (!stopped)
    ++stats_.reset_timeouts;
  if constexpr (takes_dma)
    stop_dma(stopped);
  r_.template write<reg::interrupt_status>(0xffff'0000u | bits::int_cmd_complete |
                                           bits::int_transfer_complete | bits::int_buffer_read |
                                           bits::int_buffer_write | bits::int_error);
}

template <regs::bus B>
std::uint32_t host<B>::start_dma(const sd::request& r) noexcept
  requires takes_dma
{
  const auto table = dma_.start(r);
  if (!table)
    return 0;
  r_.template write<reg::adma_address>(*table);
  return bits::tm_dma_enable;
}

template <regs::bus B>
void host<B>::stop_dma(bool stopped) noexcept
  requires takes_dma
{
  if (!dma_.running())
    return;
  if (stopped) {
    dma_.end(*cur_);
    return;
  }
  dma_.keep(*cur_);
  r_.template write<reg::signal_enable>(0); // nobody is left to answer its line
  ready_ = false;
}

template <regs::bus B>
bool host<B>::dma_step(sd::request& r, std::uint32_t st) noexcept
  requires takes_dma
{
  if (st & bits::int_transfer_complete) {
    r_.template write<reg::interrupt_status>(bits::int_transfer_complete);
    // The block count of a multi-block transfer ends at 0 (2.2.3): with blocks left, the
    // controller ended early and said nothing else.
    if (r.blocks > 1 && (r_.template read<reg::block>().raw() >> 16) != 0) {
      line_reset(true);
      ++stats_.data_errors;
      finish(std::unexpected(io::error::io_failure));
      return true;
    }
    dma_.end(r);
    if (r.data == sd::data_direction::read)
      (void)r.buffer.append(static_cast<std::uint32_t>(sd::data_bytes(r)));
    stats_.data_blocks += r.blocks;
    finish({});
    return true;
  }
  if (st & (bits::int_buffer_read | bits::int_buffer_write)) { // the port is not used
    r_.template write<reg::interrupt_status>(st & (bits::int_buffer_read | bits::int_buffer_write));
    ++stats_.stray;
    return true;
  }
  return false;
}

template <regs::bus B>
template <class Reg>
void host<B>::write_slowly(std::uint32_t value) noexcept {
  r_.template write<Reg>(value);
  time::duration wait = crossing_time;
  if (clock_hz_ != 0)
    wait = std::max<time::duration>(
        wait, time::microseconds(crossing_clocks * 1'000'000 / clock_hz_ + 1));
  const time::instant start = clock_.now();
  for (std::uint32_t i = 0; i < crossing_polls && clock_.now() - start < wait; ++i)
    (void)r_.template read<reg::present>().raw();
}

template <regs::bus B>
bool host<B>::reset(std::uint32_t which) noexcept {
  const std::uint32_t cc = r_.template read<reg::clock_control>().raw() & 0x00ff'ffff;
  write_slowly<reg::clock_control>(cc | which);
  for (std::uint32_t i = 0; i < reset_polls; ++i)
    if ((r_.template read<reg::clock_control>().raw() & which) == 0)
      return true;
  return false;
}

} // namespace vtr::sdhci

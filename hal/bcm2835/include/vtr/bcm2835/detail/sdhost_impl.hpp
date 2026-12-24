// The bodies of sdhost's operations. Their declarations and contracts are in
// `../sdhost.hpp`, which includes this file at its end; included first, it includes
// sdhost.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/bcm2835/sdhost.hpp> // IWYU pragma: keep

namespace vtr::bcm2835 {

namespace detail {
// The state machine takes a command in these.
constexpr bool sdhost_idle(std::uint32_t edm) noexcept {
  const std::uint32_t fsm = edm & sdhost_regs::edm_fsm_mask;
  return fsm == sdhost_regs::fsm_ident || fsm == sdhost_regs::fsm_data;
}
// The words in the FIFO, at most what it holds whatever the register says.
constexpr std::uint32_t sdhost_level(std::uint32_t edm) noexcept {
  return std::min((edm >> sdhost_regs::edm_level_shift) & sdhost_regs::edm_level_mask,
                  sdhost_regs::fifo_words);
}
} // namespace detail

template <regs::bus B>
void sdhost<B>::init(B bus, time::clock_ref clock, const sdhost_config& config) {
  shutdown();
  if (!config.valid())
    raise<invalid_argument>(error::bad_config);
  bus_ = bus;
  clock_ = clock;
  core_hz_ = config.core_hz;
  // SLOW_CARD: the whole divisor counts in data mode too, not only its low three bits.
  config_ = sdhost_regs::cfg_slow_card | sdhost_regs::cfg_wide_int;
  divider_ = *sdhost_divider(core_hz_, sdhost_identification_hz);
  timeout_clocks_ = core_hz_ / (divider_ + 2) / 2;
  ready_ = true;
  begin_reset();
}

template <regs::bus B>
void sdhost<B>::begin_reset() noexcept {
  using namespace sdhost_regs;
  write(vdd, 0);
  write(cmd, 0);
  write(arg, 0);
  write(tout, reset_timeout_clocks);
  write(cdiv, 0);
  write(hsts, sts_errors | sts_events);
  write(hcfg, 0);
  write(hbct, 0);
  write(hblc, 0);
  std::uint32_t mode = read(edm);
  mode &= ~((edm_threshold_mask << edm_read_threshold_shift) |
            (edm_threshold_mask << edm_write_threshold_shift));
  mode |=
      (fifo_threshold << edm_read_threshold_shift) | (fifo_threshold << edm_write_threshold_shift);
  write(edm, mode);
  power_ = power_state::off;
  power_since_ = clock_.now();
}

template <regs::bus B>
void sdhost<B>::advance_power() noexcept {
  const time::instant now = clock_.now();
  if (now - power_since_ < power_settle)
    return;
  power_since_ = now;
  if (power_ == power_state::off) {
    write(sdhost_regs::vdd, 1);
    power_ = power_state::rising;
    return;
  }
  write(sdhost_regs::hcfg, config_);
  write(sdhost_regs::cdiv, divider_);
  write(sdhost_regs::tout, timeout_clocks_);
  power_ = power_state::on;
}

template <regs::bus B>
io::result<std::uint32_t> sdhost<B>::set_clock(std::uint32_t hz) noexcept {
  const auto divider = sdhost_divider(core_hz_, hz);
  if (!ready_ || !divider)
    return std::unexpected(io::error::invalid_argument);
  const std::uint32_t actual = core_hz_ / (*divider + 2);
  divider_ = *divider;
  timeout_clocks_ = actual / 2;
  if (power_ == power_state::on) { // else advance_power() writes them
    write(sdhost_regs::cdiv, divider_);
    write(sdhost_regs::tout, timeout_clocks_);
  }
  return actual;
}

template <regs::bus B>
io::result<void> sdhost<B>::set_bus_width(std::uint8_t width) noexcept {
  if (!ready_ || (width != 1 && width != 4))
    return std::unexpected(io::error::invalid_argument);
  config_ &= ~sdhost_regs::cfg_wide_ext;
  if (width == 4)
    config_ |= sdhost_regs::cfg_wide_ext;
  if (power_ == power_state::on)
    write(sdhost_regs::hcfg, config_);
  return {};
}

template <regs::bus B>
bool sdhost<B>::poll() noexcept {
  if (!ready_) // what was submitted since is refused
    return close_all(nullptr);
  bool any = false;
  for (int round = 0; round < 64; ++round) {
    if (!ready_) // a completion shut the host down
      return any;
    if (power_ != power_state::on) {
      advance_power();
      return true;
    }
    if (cur_ == nullptr && !start_next())
      break;
    const progress did = step();
    if (did == progress::wait)
      return any;
    any = true;
    if (did == progress::look_again)
      return true;
  }
  if (cur_ == nullptr) {
    // Not DATA: it is a state of the FIFO, not an event (Linux's bcm2835-sdhost.c: "There is
    // no true data interrupt status bit"), so it may stay set after the write.
    const std::uint32_t events =
        read(sdhost_regs::hsts) & sdhost_regs::sts_events & ~sdhost_regs::sts_data;
    if (events != 0) {
      write(sdhost_regs::hsts, events);
      ++stats_.stray_events;
      any = true;
    }
  }
  return any;
}

template <regs::bus B>
void sdhost<B>::shutdown() noexcept {
  if (!ready_)
    return;
  ready_ = false;
  write(sdhost_regs::hcfg, 0);
  write(sdhost_regs::cmd, 0);
  write(sdhost_regs::hblc, 0);
  write(sdhost_regs::hsts, sdhost_regs::sts_errors | sdhost_regs::sts_events);
  write(sdhost_regs::vdd, 0);
  (void)close_all(std::exchange(cur_, nullptr));
}

template <regs::bus B>
bool sdhost<B>::close_all(sd::request* running) noexcept {
  intrusive_list<sd::request> closed;
  if (running != nullptr)
    closed.push_back(*running);
  while (sd::request* r = q_.pop_front())
    closed.push_back(*r);
  const bool any = !closed.empty();
  while (sd::request* r = closed.pop_front()) {
    r->status = std::unexpected(io::error::closed);
    r->on_complete(*r);
  }
  return any;
}

template <regs::bus B>
bool sdhost<B>::start_next() noexcept {
  cur_ = q_.pop_front();
  if (cur_ == nullptr)
    return false;
  words_ = 0;
  enter(phase::ready);
  return true;
}

template <regs::bus B>
auto sdhost<B>::step() noexcept -> progress {
  sd::request& r = *cur_;
  if (r.token.requested()) {
    ++stats_.cancels;
    return fail(io::error::canceled);
  }
  switch (phase_) {
  case phase::ready:
    return make_ready(r);
  case phase::command:
    return step_command(r);
  case phase::data:
    return step_data(r);
  case phase::settle:
    return step_settle(r);
  case phase::busy:
    return step_busy();
  }
  return progress::wait;
}

template <regs::bus B>
auto sdhost<B>::make_ready(sd::request& r) noexcept -> progress {
  const bool has_data = r.data != sd::data_direction::none;
  const std::uint64_t bytes = sd::data_bytes(r);
  if (has_data && (r.blocks == 0 || r.blocks > sdhost_regs::max_blocks || r.block_size % 4 != 0 ||
                   r.block_size == 0 || r.block_size > sdhost_regs::max_block_size ||
                   (r.data == sd::data_direction::read && r.buffer.tailroom() < bytes) ||
                   (r.data == sd::data_direction::write && r.buffer.size() != bytes))) {
    finish(std::unexpected(io::error::invalid_argument));
    return progress::moved;
  }
  const bool answered = (read(sdhost_regs::cmd) & sdhost_regs::cmd_new) == 0;
  const std::uint32_t edm = read(sdhost_regs::edm);
  const bool idle = detail::sdhost_idle(edm), empty = drained(edm);
  if (answered && idle && empty) {
    issue(r);
    return progress::moved;
  }
  if (past(command_limit))
    return fail_at_limit(io::error::io_failure);
  // The transfer of a request that failed or was canceled (begun since, perhaps), or a wait
  // for a block that is not to come.
  if (answered && !idle)
    write(sdhost_regs::edm, edm | sdhost_regs::edm_force_data_mode);
  return progress::look_again;
}

template <regs::bus B>
bool sdhost<B>::drained(std::uint32_t edm) noexcept {
  const std::uint32_t level = detail::sdhost_level(edm);
  for (std::uint32_t i = 0; i < level; ++i)
    (void)read(sdhost_regs::data);
  return level == 0;
}

template <regs::bus B>
bool sdhost<B>::expects_busy(const sd::command& c) const noexcept {
  return c.response == sd::response_type::r1b && c.index != sd::cmd::select_card &&
         (c.index != sd::cmd::stop_transmission || wrote_);
}

template <regs::bus B>
void sdhost<B>::issue(sd::request& r) noexcept {
  using namespace sdhost_regs;
  write(hsts, sts_errors | sts_events); // an earlier request's must not end this one
  std::uint32_t word = cmd_new | (r.cmd.index & cmd_index_mask), irqs = 0;
  if (r.cmd.response == sd::response_type::none)
    word |= cmd_no_response;
  if (r.cmd.response == sd::response_type::r2)
    word |= cmd_long_response;
  if (expects_busy(r.cmd)) {
    word |= cmd_busywait;
    irqs = cfg_busy_irq;
  }
  if (r.data != sd::data_direction::none) {
    const bool reading = r.data == sd::data_direction::read;
    wrote_ = !reading;
    word |= reading ? cmd_read : cmd_write;
    irqs |= reading ? cfg_data_irq : 0;
    write(hbct, r.block_size);
    write(hblc, r.blocks);
  }
  set_interrupts(irqs);
  write(arg, r.cmd.argument);
  write(cmd, word);
  ++stats_.commands;
  enter(phase::command);
}

template <regs::bus B>
auto sdhost<B>::step_command(sd::request& r) noexcept -> progress {
  using namespace sdhost_regs;
  const std::uint32_t word = read(cmd);
  if ((word & cmd_new) != 0)
    return past(command_limit) ? fail_at_limit(io::error::io_failure) : progress::look_again;
  const std::uint32_t bad = read(hsts) & sts_errors;
  // R3 carries no CRC (4.9.4): a CRC7 error of it says nothing. finish() clears it.
  const bool no_crc = r.cmd.response == sd::response_type::r3 && bad == sts_crc7;
  if (!no_crc && (bad != 0 || (word & cmd_fail) != 0))
    return fail(map_error(bad));
  r.response = {};
  if (r.cmd.response != sd::response_type::none)
    r.response[0] = read(rsp0);
  if (r.cmd.response == sd::response_type::r2) { // the register's own numbering
    r.response[1] = read(rsp1);
    r.response[2] = read(rsp2);
    r.response[3] = read(rsp3);
  }
  if (r.data != sd::data_direction::none)
    enter(phase::data);
  else if ((word & cmd_busywait) != 0)
    enter(phase::busy);
  else
    finish({});
  return progress::moved;
}

template <regs::bus B>
auto sdhost<B>::step_data(sd::request& r) noexcept -> progress {
  using namespace sdhost_regs;
  const std::uint32_t status = read(hsts);
  if ((status & sts_errors) != 0)
    return fail(map_error(status & sts_errors));
  if ((status & sts_events) != 0) // before the level is read: a later event stays
    write(hsts, status & sts_events);
  const bool reading = r.data == sd::data_direction::read;
  const std::uint32_t mode = read(edm), level = detail::sdhost_level(mode);
  const std::uint32_t block = r.block_size / 4, total = r.blocks * block;
  const std::uint32_t count = std::min(reading ? level : fifo_words - level, total - words_);
  if (count == 0) {
    if (past(wait_limit)) {
      if (!detail::sdhost_idle(mode))
        return fail_at_limit(io::error::timed_out);
      ++stats_.fifo_errors; // the block is done, and words are missing
      return fail_at_limit(io::error::io_failure);
    }
    // Inside a block the next word is a few card clocks away; between two, an interrupt
    // says that fifo_threshold words have come. None comes for a smaller block, and none
    // says that a full FIFO has room.
    const bool announced = reading && words_ % block == 0 && block >= fifo_threshold;
    return announced ? progress::wait : progress::look_again;
  }
  if (reading) {
    auto out = r.buffer.append(count * 4);
    for (std::uint32_t i = 0; i < count; ++i) {
      const std::uint32_t word = read(data);
      std::memcpy(out.data() + std::size_t{i} * 4, &word, 4);
    }
  } else {
    const std::byte* in = r.buffer.bytes().data() + std::size_t{words_} * 4;
    for (std::uint32_t i = 0; i < count; ++i) {
      std::uint32_t word;
      std::memcpy(&word, in + std::size_t{i} * 4, 4);
      write(data, word);
    }
  }
  stats_.data_blocks += (words_ + count) / block - words_ / block;
  words_ += count;
  enter(words_ == total ? phase::settle : phase::data);
  return progress::moved;
}

template <regs::bus B>
auto sdhost<B>::step_settle(sd::request& r) noexcept -> progress {
  using namespace sdhost_regs;
  const bool reading = r.data == sd::data_direction::read;
  const std::uint32_t mode = read(edm), fsm = mode & edm_fsm_mask;
  // Waiting for a block that is not to come (no CMD12 yet) is as good as idle.
  const bool waiting = fsm == (reading ? fsm_read_wait : fsm_write_start1);
  const bool empty = detail::sdhost_level(mode) == 0;
  // Read after the state: an error of the last block is there once the state says it ended.
  const std::uint32_t bad = read(hsts) & sts_errors;
  if (bad != 0)
    return fail(map_error(bad));
  if (!detail::sdhost_idle(mode) && !waiting)
    return past(wait_limit) ? fail_at_limit(io::error::timed_out) : progress::look_again;
  if (!empty) {
    if (!reading && !past(wait_limit)) // the last words are not on their way yet
      return progress::look_again;
    ++stats_.fifo_errors;
    return reading ? fail(io::error::io_failure)           // more words than it asked for
                   : fail_at_limit(io::error::io_failure); // words the card did not get
  }
  finish({}); // make_ready() takes the block out of the waiting state
  return progress::moved;
}

template <regs::bus B>
auto sdhost<B>::step_busy() noexcept -> progress {
  using namespace sdhost_regs;
  const std::uint32_t status = read(hsts);
  if ((status & sts_errors) != 0)
    return fail(map_error(status & sts_errors));
  if ((status & sts_busy) == 0)
    return past(wait_limit) ? fail_at_limit(io::error::timed_out) : progress::wait;
  finish({});
  return progress::moved;
}

template <regs::bus B>
io::error sdhost<B>::map_error(std::uint32_t bad) noexcept {
  using namespace sdhost_regs;
  if ((bad & sts_cmd_time_out) != 0) {
    ++stats_.command_timeouts;
    return io::error::timed_out;
  }
  if ((bad & sts_fifo) != 0) {
    ++stats_.fifo_errors;
    return io::error::io_failure;
  }
  if ((bad & sts_crc16) != 0) {
    ++stats_.data_errors;
    return io::error::io_failure;
  }
  if ((bad & sts_rew_time_out) != 0) {
    ++stats_.data_timeouts;
    return io::error::timed_out;
  }
  ++stats_.command_errors; // CRC7, or FAIL with no reason given
  return io::error::io_failure;
}

template <regs::bus B>
auto sdhost<B>::fail(io::error e) noexcept -> progress {
  write(sdhost_regs::hblc, 0); // no more blocks of it
  finish(std::unexpected(e));
  return progress::moved;
}

template <regs::bus B>
auto sdhost<B>::fail_at_limit(io::error e) noexcept -> progress {
  ++stats_.limits;
  ++stats_.resets;
  begin_reset();
  finish(std::unexpected(e));
  return progress::moved;
}

template <regs::bus B>
void sdhost<B>::finish(io::result<void> status) noexcept {
  if (ready_ && power_ == power_state::on) {
    set_interrupts(0);
    write(sdhost_regs::hsts, sdhost_regs::sts_errors | sdhost_regs::sts_events);
  }
  sd::request* r = std::exchange(cur_, nullptr);
  r->status = status;
  r->on_complete(*r);
}

} // namespace vtr::bcm2835

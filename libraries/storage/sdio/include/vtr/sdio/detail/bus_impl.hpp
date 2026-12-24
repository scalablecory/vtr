// The bodies of sdio::bus (../bus.hpp, which declares them with their contracts and includes
// this file at its end; include that header).
#pragma once

#include <utility>
#include <vtr/sdio/bus.hpp> // IWYU pragma: keep

namespace vtr::sdio {

namespace detail {

// CMD5's argument: 3.2 to 3.4 V, the bits as in an SD card's OCR (table 3-1).
inline constexpr std::uint32_t wanted_voltages = sd::ocr::voltage_32_34;
// R6's bit 13, ERROR; its other error bits are about the command before.
inline constexpr std::uint32_t r6_error = 1u << 13;
inline constexpr std::uint8_t cis_pointer_bytes = 3; // little-endian (table 6-2)

// Whether function 0's register at `address` is one that can be read or written twice to the
// same effect: the CCCR below the maker's range and the CIS. A code storage window, for one,
// is not: each access moves its pointer (table 6-4).
constexpr bool fixed_register(std::uint32_t address) noexcept {
  return address < cccr::vendor || (address >= cis_begin && address < cis_end);
}

// How long `bytes` take on the bus.
constexpr time::duration bus_time(std::uint64_t bytes, std::uint8_t width,
                                  std::uint32_t clock_hz) noexcept {
  return time::nanoseconds(static_cast<std::int64_t>(bytes * 8 * 1'000'000'000 / width / clock_hz));
}

} // namespace detail

// --- one command -----------------------------------------------------------------------------

template <host_controller H>
task<io::result<void>> bus<H>::send(const step& now, sd::response_type response,
                                    time::duration limit) {
  io::cancel_source expired;
  exec::executor::deadline deadline(*ex_, expired, ex_->now() + limit);
  req_.cmd = {now.command, now.argument, response};
  req_.data = now.data;
  req_.block_size = now.block_size;
  req_.blocks = now.blocks;
  req_.token = expired.token();
  req_.response = {};
  req_.status = {};
  ++stats_.commands;
  co_await sd::submit(*host_, req_);
  req_.token = {};
  if (!req_.status && req_.status.error() == io::error::canceled) // the limit
    co_return std::unexpected(io::error::timed_out);
  co_return req_.status;
}

template <host_controller H>
void bus<H>::lose_card() {
  ++stats_.lost_cards;
  lost_ = true;
  wake_waiter();
  raise<io_failure>(io::error::not_connected);
}

template <host_controller H>
task<typename bus<H>::verdict> bus<H>::ask(std::uint8_t stop) {
  step question;
  question.argument =
      stop != 0 ? direct_write(0, cccr::io_abort, stop) : direct_read(0, cccr::revision);
  for (unsigned asked = 0; asked < max_questions; ++asked) {
    ++stats_.questions;
    const io::result<void> sent = co_await send(question, r5, access_limit);
    if (sent) {
      // A later question's flags are about the question before it.
      if (asked == 0 && (req_.response[0] & flag::com_crc_error) != 0)
        co_return verdict::damaged;
      if (asked == 0 && (req_.response[0] & flag::illegal_command) != 0)
        co_return verdict::illegal;
      co_return verdict::nothing;
    }
    if (sent.error() == io::error::closed)
      raise<state_conflict>(io::error::closed);
    if (sent.error() == io::error::not_connected)
      break;
  }
  lose_card();
}

template <host_controller H>
task<std::uint32_t> bus<H>::carry_out(step now) {
  const bool data = now.data != sd::data_direction::none;
  const std::uint32_t bytes = now.block_size * now.blocks;
  const std::uint32_t offset = req_.buffer.offset(), size = req_.buffer.size();
  const time::duration limit =
      data ? access_limit + detail::bus_time(bytes, info_.bus_width, info_.clock_hz) : access_limit;
  for (unsigned repeats = 0;; ++repeats) {
    const io::result<void> sent = co_await send(now, r5, limit);
    const std::uint32_t word = req_.response[0];
    if ((word & flag::about_previous) != 0)
      ++stats_.late_reports;
    const bool refused = (word & flag::failures) != 0;
    const bool moved = now.data != sd::data_direction::read || req_.buffer.size() - size == bytes;
    if (sent && !refused && moved)
      co_return word;

    const io::error code = sent ? io::error::io_failure : sent.error();
    if (code == io::error::closed)
      raise<state_conflict>(code);
    if (code == io::error::invalid_argument)
      raise<invalid_argument>(code);
    if (code == io::error::not_connected)
      lose_card();

    // The card is selected, so its state in every R5 is not 0 (table 5-1): a word of 0 after
    // a failure means that no answer came.
    const bool answered = sent || word != 0;
    if (answered) {
      ++(refused ? stats_.failed_flags : stats_.data_errors);
    } else {
      ++(code == io::error::timed_out ? stats_.unanswered : stats_.damaged_answers);
    }
    verdict said = verdict::nothing;
    if (data || !answered) {
      if (data)
        ++stats_.aborts;
      said = co_await ask(data ? now.function : std::uint8_t{0});
    }
    if (answered)
      raise<io_failure>(code);
    if (said != verdict::nothing)
      ++stats_.refused;
    const bool again = said == verdict::damaged || (said == verdict::nothing && now.safe_twice);
    if (!again || repeats == max_repeats) {
      if (said == verdict::nothing && !now.safe_twice)
        ++stats_.unknown_effects;
      raise<io_failure>(code);
    }
    ++stats_.repeats;
    if (data)
      req_.buffer.set_region(offset, size);
  }
}

template <host_controller H>
task<void> bus<H>::write_register(std::uint32_t address, std::uint8_t value) {
  co_await carry_out({.argument = direct_write(0, address, value), .safe_twice = true});
}

template <host_controller H>
task<std::uint8_t> bus<H>::read_register(std::uint32_t address) {
  co_return r5_data(co_await carry_out({.argument = direct_read(0, address), .safe_twice = true}));
}

// --- start -------------------------------------------------------------------------------------

template <host_controller H>
task<io::result<void>> bus<H>::select() {
  io::result<void> sent =
      co_await send({.command = sd::cmd::send_relative_addr}, sd::response_type::r6, access_limit);
  if (!sent)
    co_return sent;
  const std::uint32_t address = req_.response[0] & 0xffff'0000;
  if (address == 0 || (req_.response[0] & detail::r6_error) != 0)
    co_return std::unexpected(io::error::io_failure);
  sent = co_await send({.command = sd::cmd::select_card, .argument = address},
                       sd::response_type::r1b, access_limit);
  if (!sent)
    co_return sent;
  if ((req_.response[0] & sd::status::error) != 0)
    co_return std::unexpected(io::error::io_failure);
  co_return sent;
}

template <host_controller H>
task<io::result<void>> bus<H>::identify(io::cancel_token stop) {
  if (!host_->set_bus_width(1) || !host_->set_clock(identification_hz))
    raise<io_failure>(io::error::io_failure);
  // CMD0 does not reset the I/O side (4.4); a card that is not selected does not answer this.
  (void)co_await send({.argument = direct_write(0, cccr::io_abort, cccr::card_reset)}, r5,
                      access_limit);
  io::result<void> sent =
      co_await send({.command = sd::cmd::go_idle_state}, sd::response_type::none, access_limit);
  if (!sent)
    co_return sent;

  operating_conditions card;
  std::uint32_t voltages = 0; // the first CMD5 only asks for them
  const time::instant until = ex_->now() + power_up_limit;
  for (bool chosen = false;; chosen = true) {
    sent = co_await send({.command = cmd::io_send_op_cond, .argument = voltages}, r4, access_limit);
    if (!sent) {
      // A card that a start left between CMD3 and CMD7 takes neither the reset nor CMD5
      // (figure 6-2). Selected, it takes the next try's reset.
      (void)co_await select();
      co_return sent;
    }
    card = parse_r4(req_.response[0]);
    if (chosen && card.ready)
      break;
    if (card.functions == 0 || (card.voltages & detail::wanted_voltages) == 0)
      raise<invalid_argument>(io::error::unsupported);
    if (chosen) {
      if (ex_->now() >= until)
        raise<io_failure>(io::error::timed_out);
      co_await io::pause_until(*ex_, ex_->now() + power_up_poll, stop);
    }
    if (stop.requested())
      co_return std::unexpected(io::error::canceled);
    voltages = card.voltages & detail::wanted_voltages;
  }

  sent = co_await select();
  if (!sent)
    co_return sent;
  info_.memory = card.memory;
  for (std::uint8_t n = 1; n <= card.functions; ++n)
    info_.functions[n].present = true;
  co_return io::result<void>{};
}

template <host_controller H>
task<cis_info> bus<H>::read_cis(std::uint32_t pointer_at, cis_kind kind, bool& out_present) {
  // The pointer's bytes first, then the chain's: one await for both.
  std::uint32_t pointer = 0;
  for (std::uint8_t i = 0; i < detail::cis_pointer_bytes; ++i)
    pointer |= std::uint32_t{co_await read_register(pointer_at + i)} << (8 * i);
  cis_reader reader(pointer & (address_space - 1), kind); // (its upper bits are not used)
  while (const auto address = reader.next())
    reader.take(co_await read_register(*address));
  out_present = reader.state() != cis_state::empty;
  if (out_present && reader.state() != cis_state::complete)
    raise<invalid_argument>(io::error::unsupported);
  co_return reader.found();
}

template <host_controller H>
task<void> bus<H>::describe(io::cancel_token stop) {
  info_.revision = co_await read_register(cccr::revision);
  info_.capability = co_await read_register(cccr::capability);
  bool present = false;
  const cis_info common = co_await read_cis(cccr::common_cis, cis_kind::common, present);
  if (!present)
    raise<invalid_argument>(io::error::unsupported);
  info_.manufacturer = common.manufacturer;
  info_.product = common.product;

  const bool slow = (info_.capability & cccr::low_speed) != 0;
  const bool wide = !slow || (info_.capability & cccr::low_speed_4bit) != 0;
  // The pull-up on DAT3 goes off with it: that must be before any CMD53 (table 6-2).
  co_await write_register(cccr::bus_interface, static_cast<std::uint8_t>(
                                                   cccr::pull_up_off | (wide ? cccr::width_4 : 0)));
  info_.bus_width = wide ? 4 : 1;
  std::uint32_t fastest = slow ? identification_hz : default_speed_hz;
  if (common.max_clock_hz != 0)
    fastest = std::min(common.max_clock_hz, default_speed_hz);
  const io::result<std::uint32_t> clock = host_->set_clock(fastest);
  if (!host_->set_bus_width(info_.bus_width) || !clock)
    raise<io_failure>(io::error::io_failure);
  info_.clock_hz = *clock;

  for (std::uint8_t n = 1; n <= max_function; ++n) {
    function_info& f = info_.functions[n];
    if (!f.present || stop.requested())
      continue;
    const cis_info own = co_await read_cis(fbr::base(n) + fbr::cis, cis_kind::function, f.present);
    if (!f.present)
      continue;
    const std::uint8_t code = co_await read_register(fbr::base(n) + fbr::interface_code);
    f.interface = code & 0xf;
    if (f.interface == 0xf) // the code is in the next register (table 6-4)
      f.interface = co_await read_register(fbr::base(n) + fbr::extended_code);
    f.manufacturer = own.manufacturer;
    f.product = own.product;
    f.max_block_size = own.max_block_size;
    f.ready_after = ready_poll * own.ready_ticks;
  }
}

template <host_controller H>
task<io::outcome<void>> bus<H>::start(io::cancel_token stop) {
  if (const auto got = co_await turns_.acquire(stop); !got)
    co_return std::unexpected(io::error::canceled);
  turn held(turns_);
  ++start_;
  started_ = lost_ = false;
  io_enable_ = interrupt_enable_ = ready_ = used_ = setting_up_ = 0;
  block_size_ = {};
  wake_waiter();
  io::result<void> found = std::unexpected(io::error::canceled);
  for (unsigned tries = 0; tries < max_starts && !found && !stop.requested(); ++tries) {
    info_ = {};
    found = co_await identify(stop);
  }
  if (stop.requested())
    co_return std::unexpected(io::error::canceled);
  if (!found && found.error() == io::error::closed)
    raise<state_conflict>(io::error::closed);
  if (!found)
    raise<io_failure>(found.error());
  co_await describe(stop);
  if (stop.requested())
    co_return std::unexpected(io::error::canceled);
  started_ = true;
  co_return io::outcome<void>{};
}

// --- functions ---------------------------------------------------------------------------------

template <host_controller H>
void bus<H>::check_start(std::uint32_t start) const {
  if (start != start_ || !started_)
    raise<state_conflict>(io::error::closed);
  if (lost_)
    raise<io_failure>(io::error::not_connected);
}

template <host_controller H>
typename bus<H>::function_type bus<H>::function(std::uint8_t number) {
  check_start(start_);
  if (number == 0 || number > max_function || !info_.functions[number].present)
    raise<invalid_argument>(io::error::invalid_argument);
  return function_type(*this, number, start_);
}

template <host_controller H>
bus<H>::setting_up::~setting_up() {
  if (!begun || self->start_ != start)
    return;
  self->setting_up_ &= static_cast<std::uint8_t>(~bit);
  if ((self->ready_ & bit) == 0) // it failed: no later write enables the function again
    self->io_enable_ &= static_cast<std::uint8_t>(~bit);
}

// The turn is waited for without the token: the caller undoes what was begun.
template <host_controller H>
task<bool> bus<H>::turn_function(function_type f, bool on, std::uint32_t block,
                                 time::duration limit, io::cancel_token stop) {
  const std::uint8_t bit = static_cast<std::uint8_t>(1u << f.number_);
  time::instant until{};
  for (bool written = false;; written = true) {
    if (written) {
      if (stop.requested() || ex_->now() >= until)
        co_return false;
      co_await io::pause_until(*ex_, ex_->now() + ready_poll, stop);
    }
    (void)co_await turns_.acquire();
    turn held(turns_);
    check_start(f.start_);
    if (!written) {
      if (on && (info_.capability & cccr::multi_block) != 0) {
        const std::uint32_t at = fbr::base(f.number_) + fbr::block_size;
        for (std::uint8_t i = 0; i < 2; ++i)
          co_await write_register(at + i, static_cast<std::uint8_t>(block >> (8 * i)));
        block_size_[f.number_] = static_cast<std::uint16_t>(block);
      }
      io_enable_ = static_cast<std::uint8_t>(on ? io_enable_ | bit : io_enable_ & ~bit);
      used_ |= bit;
      co_await write_register(cccr::io_enable, io_enable_);
      until = ex_->now() + limit;
    }
    if (((co_await read_register(cccr::io_ready) & bit) != 0) == on) {
      if (on)
        ready_ |= bit;
      co_return true;
    }
  }
}

template <host_controller H>
task<io::outcome<void>> bus<H>::enable(function_type f, function_config config,
                                       io::cancel_token stop) {
  setting_up mine{this, f.start_, static_cast<std::uint8_t>(1u << f.number_)};
  std::uint32_t block = config.block_size;
  bool used = false;
  {
    if (const auto got = co_await turns_.acquire(stop); !got)
      co_return std::unexpected(io::error::canceled);
    turn held(turns_);
    if (stop.requested()) // a free turn is given without a look at the token; so below
      co_return std::unexpected(io::error::canceled);
    check_start(f.start_);
    const std::uint32_t most = std::min<std::uint32_t>(f.info().max_block_size, max_bytes);
    if (block == 0)
      block = most;
    if (!config.valid() || block > most)
      raise<invalid_argument>(io::error::invalid_argument);
    if (((ready_ | setting_up_) & mine.bit) != 0)
      raise<state_conflict>(io::error::exists);
    used = (used_ & mine.bit) != 0;
    setting_up_ |= mine.bit;
    mine.begun = true;
  }
  time::duration limit = config.ready_limit;
  if (limit == time::duration{})
    limit = std::max(f.info().ready_after, ready_limit);
  // A function that has run is turned off first, until it says so: only then does turning
  // it on reset it (table 6-2, IOEx).
  bool turned = true;
  for (bool on = !used; turned; on = true) {
    turned = co_await turn_function(f, on, block, limit, stop);
    if (on)
      break;
  }
  if (turned)
    co_return io::outcome<void>{};

  (void)co_await disable(f, {});
  if (stop.requested())
    co_return std::unexpected(io::error::canceled);
  raise<io_failure>(io::error::timed_out);
}

template <host_controller H>
task<io::outcome<void>> bus<H>::disable(function_type f, io::cancel_token stop) {
  if (const auto got = co_await turns_.acquire(stop); !got)
    co_return std::unexpected(io::error::canceled);
  turn held(turns_);
  if (stop.requested())
    co_return std::unexpected(io::error::canceled);
  check_start(f.start_);
  const std::uint8_t bit = static_cast<std::uint8_t>(1u << f.number_);
  ready_ &= static_cast<std::uint8_t>(~bit);
  io_enable_ &= static_cast<std::uint8_t>(~bit);
  co_await write_register(cccr::io_enable, io_enable_);
  co_return io::outcome<void>{};
}

template <host_controller H>
task<io::outcome<std::uint8_t>> bus<H>::read_byte(function_type f, std::uint32_t address,
                                                  io::cancel_token stop) {
  if (const auto got = co_await turns_.acquire(stop); !got)
    co_return std::unexpected(io::error::canceled);
  turn held(turns_);
  if (stop.requested())
    co_return std::unexpected(io::error::canceled);
  check_start(f.start_);
  if (address >= address_space)
    raise<invalid_argument>(io::error::invalid_argument);
  if (f.number_ != 0 && ((ready_ >> f.number_) & 1) == 0)
    raise<state_conflict>(io::error::closed);
  const std::uint32_t word =
      co_await carry_out({.argument = direct_read(f.number_, address),
                          .safe_twice = f.number_ == 0 && detail::fixed_register(address)});
  co_return r5_data(word);
}

template <host_controller H>
task<io::outcome<void>> bus<H>::write_byte(function_type f, std::uint32_t address,
                                           std::uint8_t value, io::cancel_token stop) {
  if (const auto got = co_await turns_.acquire(stop); !got)
    co_return std::unexpected(io::error::canceled);
  turn held(turns_);
  if (stop.requested())
    co_return std::unexpected(io::error::canceled);
  check_start(f.start_);
  if (address >= address_space)
    raise<invalid_argument>(io::error::invalid_argument);
  if (f.number_ == 0 && (address < cccr::vendor || address >= cccr::vendor_end))
    raise<invalid_argument>(io::error::invalid_argument);
  if (f.number_ != 0 && ((ready_ >> f.number_) & 1) == 0)
    raise<state_conflict>(io::error::closed);
  co_await carry_out({.argument = direct_write(f.number_, address, value)});
  co_return io::outcome<void>{};
}

template <host_controller H>
task<io::outcome<std::uint8_t>> bus<H>::read_common(std::uint32_t address, io::cancel_token stop) {
  return read_byte(function_type(*this, 0, start_), address, stop);
}

template <host_controller H>
task<io::outcome<void>> bus<H>::write_common(std::uint32_t address, std::uint8_t value,
                                             io::cancel_token stop) {
  return write_byte(function_type(*this, 0, start_), address, value, stop);
}

// --- transfers ---------------------------------------------------------------------------------

template <host_controller H>
typename bus<H>::step bus<H>::next_step(std::uint8_t function, sd::data_direction way,
                                        std::uint32_t at, addressing mode,
                                        std::uint32_t left) const noexcept {
  const std::uint32_t block = block_size_[function];
  const bool blocks = block != 0 && left >= block;
  step now{.command = cmd::io_rw_extended, .function = function, .data = way};
  if (blocks) {
    now.block_size = block;
    now.blocks = std::min(left / block, max_blocks);
  } else {
    now.block_size =
        std::min({left, std::uint32_t{info_.functions[function].max_block_size}, max_bytes});
    now.blocks = 1;
  }
  now.argument = extended(way == sd::data_direction::write, function, blocks, mode, at,
                          blocks ? now.blocks : now.block_size);
  return now;
}

template <host_controller H>
task<io::completion<std::size_t>>
bus<H>::transfer(function_type f, sd::data_direction way, std::uint32_t address, addressing mode,
                 std::uint32_t bytes, vtr::lease buffer, io::cancel_token stop) {
  if (const auto got = co_await turns_.acquire(stop); !got)
    co_return io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(buffer)};
  turn held(turns_);
  if (stop.requested())
    co_return io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(buffer)};
  check_start(f.start_);
  if (bytes == 0 || address >= address_space ||
      (mode == addressing::counting && bytes > address_space - address) ||
      (way == sd::data_direction::read && buffer.tailroom() < bytes))
    raise<invalid_argument>(io::error::invalid_argument);
  if (((ready_ >> f.number_) & 1) == 0)
    raise<state_conflict>(io::error::closed);

  const std::uint32_t offset = buffer.offset(), size = buffer.size();
  req_.buffer = std::move(buffer);
  lease_holder holder{&req_};
  std::uint32_t done = 0;
  while (done < bytes && !(done != 0 && stop.requested())) {
    const std::uint32_t at = mode == addressing::counting ? address + done : address;
    const step now = next_step(f.number_, way, at, mode, bytes - done);
    const std::uint32_t moves = now.block_size * now.blocks;
    if (way == sd::data_direction::write)
      req_.buffer.set_region(offset + done, moves);
    co_await carry_out(now);
    (way == sd::data_direction::write ? stats_.bytes_written : stats_.bytes_read) += moves;
    done += moves;
  }
  const bool whole = done == bytes;
  req_.buffer.set_region(offset, whole && way == sd::data_direction::read ? size + bytes : size);
  io::completion<std::size_t> result{std::size_t{bytes}, std::move(req_.buffer)};
  if (!whole)
    result.status = std::unexpected(io::error::canceled);
  co_return result;
}

template <host_controller H>
task<io::completion<std::size_t>> bus<H>::read(function_type f, std::uint32_t address,
                                               addressing mode, std::uint32_t bytes,
                                               vtr::lease into, io::cancel_token stop) {
  return transfer(f, sd::data_direction::read, address, mode, bytes, std::move(into), stop);
}

template <host_controller H>
task<io::completion<std::size_t>> bus<H>::write(function_type f, std::uint32_t address,
                                                addressing mode, vtr::lease data,
                                                io::cancel_token stop) {
  const std::uint32_t bytes = data.size();
  return transfer(f, sd::data_direction::write, address, mode, bytes, std::move(data), stop);
}

// --- the card's interrupt ----------------------------------------------------------------------

template <host_controller H>
void bus<H>::wake_waiter() noexcept {
  if (waiting_ && !std::exchange(woken_, true))
    raised_.release();
}

template <host_controller H>
bus<H>::wait_end::~wait_end() {
  self->host_->disarm_card_interrupt();
  while (self->raised_.try_acquire()) { // a unit that came too late for this waiter
  }
  self->waiting_ = self->woken_ = false;
}

template <host_controller H>
task<io::outcome<std::uint8_t>> bus<H>::wait_interrupt(std::uint8_t mask, io::cancel_token stop) {
  const std::uint32_t start = start_;
  check_start(start);
  bool known = mask != 0 && (mask & 1) == 0;
  for (std::uint8_t n = 1; n <= max_function; ++n)
    known = known && (((mask >> n) & 1) == 0 || info_.functions[n].present);
  if (!known)
    raise<invalid_argument>(io::error::invalid_argument);
  if (waiting_)
    raise<state_conflict>(io::error::exists);
  waiting_ = true;
  wait_end end{this};

  const auto enabled = static_cast<std::uint8_t>(mask | cccr::master_interrupt);
  for (bool look = false;; look = !look) { // sets the interrupt up, then looks who has it
    if (const auto got = co_await turns_.acquire(stop); !got)
      co_return std::unexpected(io::error::canceled);
    {
      turn held(turns_);
      if (stop.requested())
        co_return std::unexpected(io::error::canceled);
      check_start(start);
      const bool write = !look && interrupt_enable_ != enabled;
      if (look || write) {
        if (write)
          interrupt_enable_ = 0; // not known, should the write fail
        const std::uint32_t word =
            co_await carry_out({.argument = write ? direct_write(0, cccr::interrupt_enable, enabled)
                                                  : direct_read(0, cccr::interrupt_pending),
                                .safe_twice = true});
        if (write)
          interrupt_enable_ = enabled;
        else if ((r5_data(word) & mask) != 0)
          co_return static_cast<std::uint8_t>(r5_data(word) & mask);
      }
    }
    if (look) {
      ++stats_.idle_interrupts;
      co_await io::pause_until(*ex_, ex_->now() + spurious_pause, stop);
      continue;
    }
    host_->arm_card_interrupt(&on_interrupt, this);
    if (const auto got = co_await raised_.acquire(stop); !got)
      co_return std::unexpected(io::error::canceled);
    woken_ = false;
  }
}

} // namespace vtr::sdio

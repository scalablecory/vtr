// The bodies of sim_card's commands, data blocks and registers, and of sim_host's poll and
// shutdown. Their declarations and contracts are in `../sim_card.hpp`, which includes this
// file at its end; included first, it includes sim_card.hpp, which then finishes this
// file's definitions.
#pragma once

#include <vtr/sd/testing/sim_card.hpp> // IWYU pragma: keep

namespace vtr::sd::testing {

inline void sim_card::reset() {
  state_ = card_state::idle;
  ocr_ = ocr::voltage_window;
  rca_ = 0;
  width_ = 1;
  cmd8_ = high_speed_ = switching_ = false;
}

inline void sim_card::power_cycle() {
  reset();
  build_registers();
  pending_ = 0;
  app_ = multi_ = blocklen_set_ = false;
  o_.power_up_polls = 3;
}

// The controller's clock and timing against the card's, where the card's speed counts.
inline void sim_card::check_bus() {
  if (bus_hz == 0 || state_ == card_state::idle || state_ == card_state::ready ||
      state_ == card_state::ident || state_ == card_state::stby)
    return;
  if (bus_high_speed != high_speed_)
    violations.push_back("a command at another bus timing than the card's");
  if (bus_hz > (high_speed_ ? 50'000'000u : 25'000'000u))
    violations.push_back("a clock over the card's bus speed");
}

// SWITCH_FUNC (4.3.10): the status that goes out on the data lines, in the order of table
// 4-13, bit 511 first.
inline reply& sim_card::switch_function(reply& r, std::uint32_t argument) {
  if (state_ != card_state::tran)
    return illegal(r);
  const bool set = (argument & (1u << 31)) != 0;
  const std::uint32_t asked = argument & 0xf;
  if ((argument & 0x00ff'fff0) != 0x00ff'fff0 || (argument & 0x7f00'0000) != 0)
    violations.push_back("CMD6 for a group other than the bus speed, or a reserved bit set");
  const std::uint32_t current = high_speed_ ? 1 : 0;
  std::uint32_t selected = asked == 0xf ? current : asked;
  if (selected > (o_.high_speed ? 1u : 0u) || (set && switch_refused))
    selected = 0xf;
  switch_status_.fill(std::byte{});
  switch_status_[1] = std::byte{100};             // mA
  for (std::size_t group = 0; group < 5; ++group) // groups 6 to 2: their default function
    switch_status_[2 + 2 * group + 1] = std::byte{1};
  switch_status_[13] = o_.high_speed ? std::byte{3} : std::byte{1};
  switch_status_[16] = static_cast<std::byte>(selected);
  switching_ = true;
  next_speed_ = set && selected != 0xf ? selected == 1 : high_speed_;
  multi_ = false;
  state_ = card_state::data;
  return r1(r, 0, card_state::tran);
}

inline reply& sim_card::block_command(reply& r, const sd::command& c) {
  if (state_ != card_state::tran)
    return illegal(r);
  const bool write = c.index == cmd::write_block || c.index == cmd::write_multiple_block;
  if (!o_.high_capacity && !blocklen_set_)
    violations.push_back("a data command on SDSC before SET_BLOCKLEN");
  std::uint64_t lba = c.argument;
  if (!o_.high_capacity) {
    if (c.argument % 512) {
      violations.push_back("an SDSC byte address not on a block");
      return status_error(r, status::address_error);
    }
    lba = c.argument / 512;
  }
  if (lba >= o_.blocks)
    return status_error(r, status::out_of_range);
  if (write && write_protected)
    return status_error(r, status::wp_violation);
  at_ = lba;
  multi_ = c.index == cmd::read_multiple_block || c.index == cmd::write_multiple_block;
  state_ = write ? card_state::rcv : card_state::data;
  return r1(r, 0, card_state::tran);
}

inline reply
sim_card::command(const sd::command& c) { // sd::, as `command` names this function here
  ++commands;
  reply r;
  const bool app = std::exchange(app_, false);
  log.push_back(static_cast<std::uint8_t>(app ? c.index + 100 : c.index));
  if (removed || no_answer.contains(c.index)) {
    r.answered = removed && empty_reads_zero;
    return r;
  }
  if (c.index != cmd::go_idle_state) // which starts the bus over, at default speed
    check_bus();
  // A command that ends a data state (CMD12, CMD0) or that comes in one.
  if ((state_ == card_state::data || state_ == card_state::rcv) &&
      c.index != cmd::stop_transmission && c.index != cmd::send_status &&
      c.index != cmd::go_idle_state) {
    violations.push_back("a command during a data transfer other than CMD12 or CMD13");
    return illegal(r);
  }
  if (app) {
    switch (c.index) {
    case cmd::sd_send_op_cond:
      if (state_ != card_state::idle)
        return illegal(r);
      if (!never_powered_up && --o_.power_up_polls < 0) {
        ocr_ |= ocr::busy;
        if (o_.high_capacity && (c.argument & ocr::ccs))
          ocr_ |= ocr::ccs;
        state_ = card_state::ready;
      }
      if (o_.high_capacity && !(c.argument & ocr::ccs))
        violations.push_back("ACMD41 without HCS to a high-capacity card");
      r.answered = true;
      r.words[0] = ocr_;
      return finish(r);
    case cmd::set_bus_width:
      if (state_ != card_state::tran)
        return illegal(r);
      if (c.argument != 0 && c.argument != 2)
        return status_error(r, status::illegal_command);
      width_ = c.argument == 2 ? 4 : 1;
      return r1(r, status::app_cmd);
    default:
      return illegal(r);
    }
  }
  switch (c.index) {
  case cmd::go_idle_state:
    reset();
    return r; // no response
  case cmd::switch_func:
    if (!o_.switch_command)
      return illegal(r);
    return switch_function(r, c.argument);
  case cmd::send_if_cond:
    if (!o_.version2) {
      // A version 1 card does not know CMD8: no answer, and ILLEGAL_COMMAND in the next
      // response (4.3.13, 4.10.1), which is the first CMD55's. Not the driver's fault.
      pending_ |= status::illegal_command;
      return r;
    }
    if (state_ != card_state::idle)
      return r;
    cmd8_ = true;
    r.answered = true;
    r.words[0] = answer_cmd8_wrongly ? 0x1bb : (c.argument & 0xfff);
    return finish(r);
  case cmd::app_cmd:
    if (cmd55_without_app_cmd)
      return r1(r, 0);
    app_ = true;
    return r1(r, status::app_cmd);
  case cmd::all_send_cid:
    if (state_ != card_state::ready)
      return illegal(r);
    state_ = card_state::ident;
    r.answered = true;
    r.long_response = true;
    r.words = cid_;
    return finish(r);
  case cmd::send_relative_addr:
    if (state_ != card_state::ident && state_ != card_state::stby)
      return illegal(r);
    state_ = card_state::stby;
    rca_ = o_.zero_rca_answers-- > 0 ? 0 : o_.rca;
    r.answered = true;
    r.words[0] = std::uint32_t{rca_} << 16 | (std::uint32_t{state_bits()} & 0x1e00) | r6_status;
    return finish(r);
  case cmd::send_csd:
    if (state_ != card_state::stby || c.argument >> 16 != rca_)
      return addressed_elsewhere(r, c);
    r.answered = true;
    r.long_response = true;
    r.words = csd_;
    return finish(r);
  case cmd::select_card:
    if (c.argument >> 16 != rca_ || rca_ == 0) {
      if (state_ == card_state::tran)
        state_ = card_state::stby; // deselected
      return r;
    }
    if (state_ != card_state::stby)
      return illegal(r);
    state_ = card_state::tran;
    return r1(r, 0, card_state::stby);
  case cmd::send_status:
    ++status_reads;
    if (c.argument >> 16 != rca_)
      return addressed_elsewhere(r, c);
    if (state_ == card_state::prg && program_error != 0 && !program_error_late)
      pending_ |= std::exchange(program_error, 0); // found while programming
    if (state_ == card_state::prg && busy_left_-- <= 0) {
      state_ = card_state::tran;
      if (program_error_late)
        pending_ |= std::exchange(program_error, 0);
    }
    return r1(r, 0);
  case cmd::set_blocklen:
    if (state_ != card_state::tran)
      return illegal(r);
    if (o_.high_capacity && c.argument != 512)
      return status_error(r, status::block_len_error);
    if (c.argument != 512) {
      violations.push_back("a block length other than 512");
      return status_error(r, status::block_len_error);
    }
    blocklen_set_ = true;
    return r1(r, 0);
  case cmd::stop_transmission: {
    if (state_ != card_state::data && state_ != card_state::rcv)
      return illegal(r);
    ++stops;
    const card_state before = state_;
    if (state_ == card_state::rcv) {
      state_ = card_state::prg;
      busy_left_ = busy_status_reads;
    } else {
      state_ = card_state::tran;
    }
    return r1(r, 0, before);
  }
  case cmd::read_single_block:
  case cmd::read_multiple_block:
  case cmd::write_block:
  case cmd::write_multiple_block:
    return block_command(r, c);
  default:
    return illegal(r);
  }
}

// Whether the next data block's CRC is bad.
inline bool sim_card::spoils_block() noexcept {
  if (data_crc_errors > 0) {
    --data_crc_errors;
    return true;
  }
  if (!high_speed_ || bad_after < 0)
    return false;
  if (bad_after == 0)
    return true;
  --bad_after;
  return false;
}

inline bool sim_card::read_block(std::span<std::byte> out, bool& crc) {
  crc = false;
  if (removed && empty_reads_zero) {
    std::ranges::fill(out, std::byte{});
    return true;
  }
  if (removed || state_ != card_state::data) {
    if (!removed)
      violations.push_back("a data block read with no read in progress");
    return false;
  }
  if (!switching_ && at_ >= o_.blocks) { // a multi-block read past the end (4.3.3)
    pending_ |= status::out_of_range;
    return false;
  }
  if (data_stalls > 0) {
    --data_stalls;
    return false;
  }
  if (!switching_ && unreadable.contains(at_)) {
    pending_ |= status::card_ecc_failed;
    return false;
  }
  const std::span<const std::byte> from =
      switching_ ? std::span<const std::byte>(switch_status_) : block(at_);
  if (out.size() != from.size()) {
    violations.push_back("a data block of another size than the card sends");
    return false;
  }
  std::memcpy(out.data(), from.data(), from.size());
  crc = spoils_block();
  if (switching_) {
    crc |= bad_switch_status > 0 && --bad_switch_status == 0;
    switching_ = false;
    high_speed_ = next_speed_;
  } else {
    ++at_;
    ++blocks_read;
  }
  if (!multi_)
    state_ = card_state::tran;
  return true;
}

inline bool sim_card::write_block(std::span<const std::byte> in, bool& crc) {
  crc = false;
  if (removed || state_ != card_state::rcv) {
    if (!removed)
      violations.push_back("a data block written with no write in progress");
    return false;
  }
  if (at_ >= o_.blocks) {
    pending_ |= status::out_of_range;
    return false;
  }
  crc = spoils_block();
  if (crc)
    return true;
  std::memcpy(block(at_).data(), in.data(), 512);
  unreadable.erase(at_);
  ++at_;
  ++blocks_written;
  if (removed_after_writes > 0 && --removed_after_writes == 0)
    removed = true;
  if (!multi_) {
    state_ = card_state::prg;
    busy_left_ = busy_status_reads;
  }
  return true;
}

inline reply& sim_card::r1(reply& r, std::uint32_t extra, std::optional<card_state> shown) {
  r.answered = true;
  const card_state s = shown ? *shown : state_;
  // READY_FOR_DATA: the card's buffer is free, which it is not while programming.
  r.words[0] = pending_ | extra | (static_cast<std::uint32_t>(s) << 9) |
               (s != card_state::prg ? status::ready_for_data : 0);
  pending_ = 0;
  return finish(r);
}

inline void sim_card::build_registers() {
  // CID (5.2): manufacturer 0x02, OEM "VT", product "SDSIM", serial 0x12345678.
  put(cid_, 127, 120, 0x02);
  put(cid_, 119, 112, 'V');
  put(cid_, 111, 104, 'T');
  const char* name = "SDSIM";
  for (unsigned i = 0; i < 5; ++i)
    put(cid_, 103 - 8 * i, 96 - 8 * i, static_cast<std::uint8_t>(name[i]));
  put(cid_, 55, 24, o_.serial);
  // CSD (5.3). CCC: classes 0, 2, 4, 5, 7 and 8, and 10 for SWITCH_FUNC.
  put(csd_, 103, 96, o_.tran_speed);
  put(csd_, 95, 84, o_.switch_command ? 0x5b5 : 0x1b5);
  if (o_.high_capacity) {
    put(csd_, 127, 126, 1);
    put(csd_, 83, 80, 9);
    put(csd_, 69, 48, static_cast<std::uint32_t>(o_.blocks / 1024 - 1));
  } else {
    // blocks = (C_SIZE + 1) * 2^(C_SIZE_MULT + 2) with 512-byte READ_BL_LEN.
    put(csd_, 127, 126, 0);
    put(csd_, 83, 80, 9);
    std::uint32_t mult = 0;
    while ((o_.blocks >> (mult + 2)) > 4096)
      ++mult;
    put(csd_, 73, 62, static_cast<std::uint32_t>((o_.blocks >> (mult + 2)) - 1));
    put(csd_, 49, 47, mult);
  }
  ocr_ = ocr::voltage_window;
}

inline bool sim_host::poll() noexcept {
  request* r = cur_;
  if (r == nullptr) {
    r = q_.pop_front();
    if (r == nullptr)
      return false;
    cur_ = r;
    phase_ = 0;
    moved_ = 0;
    ++started;
  }
  if (r->token.requested()) {
    finish(std::unexpected(io::error::canceled));
    return true;
  }
  if (hang)
    return false;
  if (phase_ == 0) {
    phase_ = 1;
    if (!present) {
      finish(std::unexpected(io::error::not_connected));
      return true;
    }
    if (r->data != data_direction::none &&
        (r->block_size != sim_card::block_size(r->cmd.index) || r->blocks == 0 ||
         (r->data == data_direction::read && r->buffer.tailroom() < data_bytes(*r)) ||
         (r->data == data_direction::write && r->buffer.size() != data_bytes(*r)))) {
      finish(std::unexpected(io::error::invalid_argument));
      return true;
    }
    if (clock_hz == 0)
      card_->violations.push_back("a command with the SD clock stopped");
    const reply rep = card_->command(r->cmd);
    if (r->cmd.response != response_type::none) {
      if (!rep.answered) {
        finish(std::unexpected(io::error::timed_out));
        return true;
      }
      if (rep.crc_error && r->cmd.response != response_type::r3) {
        finish(std::unexpected(io::error::io_failure));
        return true;
      }
      r->response = rep.words;
    }
    if (r->data == data_direction::none || (rep.words[0] & status::errors)) {
      finish({});
      return true;
    }
    return true;
  }
  // One data block.
  bool crc = false;
  if (r->data == data_direction::read) {
    std::array<std::byte, 512> b{};
    if (!card_->read_block(std::span(b).first(r->block_size), crc)) {
      finish(std::unexpected(io::error::timed_out));
      return true;
    }
    if (lose_read_blocks > 0) {
      --lose_read_blocks; // a controller that drops a block and reports nothing
    } else {
      std::memcpy(r->buffer.append(r->block_size).data(), b.data(), r->block_size);
    }
  } else {
    if (!card_->write_block(r->buffer.bytes().subspan(moved_ * 512, 512), crc)) {
      finish(std::unexpected(io::error::timed_out));
      return true;
    }
  }
  if (crc) {
    finish(std::unexpected(io::error::io_failure));
    return true;
  }
  if (++moved_ == r->blocks)
    finish({});
  return true;
}

inline void sim_host::shutdown() noexcept {
  if (cur_)
    finish(std::unexpected(io::error::closed));
  while (request* r = q_.pop_front()) {
    r->status = std::unexpected(io::error::closed);
    r->on_complete(*r);
  }
}

} // namespace vtr::sd::testing

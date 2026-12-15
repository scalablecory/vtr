// The bodies of sim_card's commands, data blocks and registers, and of sim_host's poll and
// shutdown. Their declarations and contracts are in `../sim_card.hpp`, which includes this
// file at its end; included first, it includes sim_card.hpp, which then finishes this
// file's definitions.
#pragma once

#include <vtr/sd/testing/sim_card.hpp> // IWYU pragma: keep

namespace vtr::sd::testing {

inline void sim_card::power_cycle() {
  state_ = card_state::idle;
  ocr_ = ocr::voltage_window;
  rca_ = 0;
  width_ = 1;
  pending_ = 0;
  app_ = cmd8_ = multi_ = blocklen_set_ = false;
  o_.power_up_polls = 3;
}

inline reply
sim_card::command(const sd::command& c) { // sd::, as `command` names this function here
  ++commands;
  reply r;
  const bool app = std::exchange(app_, false);
  log.push_back(static_cast<std::uint8_t>(app ? c.index + 100 : c.index));
  if (removed || no_answer.contains(c.index))
    return r;
  // A command that ends a data state (CMD12) or that comes in one.
  if ((state_ == card_state::data || state_ == card_state::rcv) &&
      c.index != cmd::stop_transmission && c.index != cmd::send_status) {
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
    state_ = card_state::idle;
    ocr_ = ocr::voltage_window;
    rca_ = 0;
    width_ = 1;
    cmd8_ = false;
    return r; // no response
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
  case cmd::write_multiple_block: {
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
  default:
    return illegal(r);
  }
}

inline bool sim_card::read_block(std::span<std::byte> out, bool& crc) {
  crc = false;
  if (removed || state_ != card_state::data) {
    if (!removed)
      violations.push_back("a data block read with no read in progress");
    return false;
  }
  if (at_ >= o_.blocks) { // a multi-block read past the end (4.3.3)
    pending_ |= status::out_of_range;
    return false;
  }
  if (data_stalls > 0) {
    --data_stalls;
    return false;
  }
  std::memcpy(out.data(), block(at_).data(), 512);
  ++at_;
  ++blocks_read;
  if (data_crc_errors > 0) {
    --data_crc_errors;
    crc = true;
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
  if (data_crc_errors > 0) {
    --data_crc_errors;
    crc = true;
    return true;
  }
  std::memcpy(block(at_).data(), in.data(), 512);
  ++at_;
  ++blocks_written;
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
  put(cid_, 55, 24, 0x12345678);
  // CSD (5.3).
  put(csd_, 103, 96, o_.tran_speed);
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
        (r->block_size != 512 || r->blocks == 0 ||
         (r->data == data_direction::read && r->buffer.tailroom() < data_bytes(*r)) ||
         (r->data == data_direction::write && r->buffer.size() != data_bytes(*r)))) {
      finish(std::unexpected(io::error::invalid_argument));
      return true;
    }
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
    if (!card_->read_block(b, crc)) {
      finish(std::unexpected(io::error::timed_out));
      return true;
    }
    if (lose_read_blocks > 0) {
      --lose_read_blocks; // a controller that drops a block and reports nothing
    } else {
      std::memcpy(r->buffer.append(512).data(), b.data(), 512);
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

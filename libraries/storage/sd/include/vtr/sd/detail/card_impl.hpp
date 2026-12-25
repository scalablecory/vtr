// The bodies of sd::card's operations: init and identification, the block reads and
// writes, flush, and the commands under them. Their declarations and contracts are in
// `../card.hpp`, which includes this file at its end; included first, it includes card.hpp,
// which then finishes this file's definitions.
#pragma once

#include <vtr/sd/card.hpp> // IWYU pragma: keep

namespace vtr::sd {

template <host_controller H, io::timer_service T>
io::block_geometry card<H, T>::geometry() const noexcept {
  io::block_geometry g;
  g.block_size = block_bytes;
  g.block_count = info_.blocks;
  g.max_transfer_blocks = max_transfer_blocks;
  g.buffer_alignment = 4; // controllers move 32-bit words
  g.queue_depth = 1;
  g.volatile_cache = false;
  g.native_fua = true;
  if constexpr (requires { typename H::asks_lock_switch; })
    g.read_only = h_->write_protected();
  return g;
}

template <host_controller H, io::timer_service T>
task<io::result<void>> card<H, T>::init(io::cancel_token stop) {
  if (busy_) { // refused: nothing changes, the running request goes on
    ++stats_.refused_busy;
    co_return std::unexpected(io::error::no_buffer_space);
  }
  ready_ = false;
  busy_ = true;
  const in_use end(*this);
  auto r = co_await identify(stop);
  hand_out(r.has_value());
  co_return r;
}

template <host_controller H, io::timer_service T>
task<io::completion<std::size_t>> card<H, T>::read(std::uint64_t lba, std::uint32_t count,
                                                   vtr::lease buffer, io::cancel_token stop) {
  if (stop.requested())
    co_return io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(buffer)};
  if (!ready_) // before the geometry check: no card, no geometry
    co_return io::block_failed(io::error::closed, std::move(buffer));
  if (auto e = enter(); !e)
    co_return io::block_failed(e.error(), std::move(buffer));
  in_use now(*this);
  if (lost_) {
    task<io::result<void>> found = find_card(stop);
    if (auto e = co_await std::move(found); !e)
      co_return io::block_failed(e.error(), std::move(buffer));
  }
  const auto bytes = io::check_block_read(geometry(), lba, count, buffer);
  if (!bytes)
    co_return io::block_failed(bytes.error(), std::move(buffer));
  ++stats_.reads;
  request& q = req_;
  q.cmd = {count == 1 ? cmd::read_single_block : cmd::read_multiple_block, address(lba),
           response_type::r1};
  q.data = data_direction::read;
  q.blocks = count;
  const std::uint32_t before = buffer.size();
  q.buffer = std::move(buffer);
  now.transfers(true);
  io::result<void> r = co_await run(q, stop);
  if (r)
    r = check_tran(q.response[0]);
  buffer = std::move(q.buffer);
  if (r && buffer.size() - before != *bytes) { // a controller that lost data and said nothing
    ++stats_.transfer_errors;
    r = std::unexpected(io::error::io_failure);
  }
  if (count > 1 || !r) {
    const std::uint32_t expected = lba + count == info_.blocks ? status::out_of_range : 0;
    r = co_await finish_transfer(r, count > 1, false, expected, stop);
  }
  now.transfers(false);
  if (!r) {
    if (buffer.size() > before) // a canceled read's lease comes back as it went in
      buffer.trim_back(buffer.size() - before);
    co_return io::block_failed(r.error(), std::move(buffer));
  }
  stats_.blocks_read += count;
  co_return io::completion<std::size_t>{*bytes, std::move(buffer)};
}

template <host_controller H, io::timer_service T>
task<io::completion<std::size_t>> card<H, T>::write(std::uint64_t lba, vtr::lease data,
                                                    io::cancel_token stop, io::block_write) {
  if (stop.requested())
    co_return io::completion<std::size_t>{std::unexpected(io::error::canceled), std::move(data)};
  if (!ready_)
    co_return io::block_failed(io::error::closed, std::move(data));
  if (auto e = enter(); !e)
    co_return io::block_failed(e.error(), std::move(data));
  in_use now(*this);
  if (lost_) {
    task<io::result<void>> found = find_card(stop);
    if (auto e = co_await std::move(found); !e)
      co_return io::block_failed(e.error(), std::move(data));
  }
  const auto count = io::check_block_write(geometry(), lba, data);
  if (!count)
    co_return io::block_failed(count.error(), std::move(data));
  ++stats_.writes;
  request& q = req_;
  q.cmd = {*count == 1 ? cmd::write_block : cmd::write_multiple_block, address(lba),
           response_type::r1};
  q.data = data_direction::write;
  q.blocks = *count;
  q.buffer = std::move(data);
  now.transfers(true);
  io::result<void> r = co_await run(q, stop);
  if (r)
    r = check_tran(q.response[0]);
  data = std::move(q.buffer);
  // A write is done when the card has programmed it: CMD12 after a multi-block write,
  // then wait for the transfer state (also after a failure, so the next request finds
  // the card idle).
  r = co_await finish_transfer(r, *count > 1, true, 0, stop);
  now.transfers(false);
  if (!r)
    co_return io::block_failed(r.error(), std::move(data));
  stats_.blocks_written += *count;
  co_return io::completion<std::size_t>{std::size_t{*count} * block_bytes, std::move(data)};
}

template <host_controller H, io::timer_service T>
task<io::outcome<void>> card<H, T>::check_idle(io::cancel_token stop) {
  if (stop.requested())
    co_return std::unexpected(io::error::canceled);
  if (auto e = enter(); !e)
    co_return io::block_failed(e.error());
  const in_use end(*this);
  if (lost_) {
    task<io::result<void>> found = find_card(stop);
    if (auto e = co_await std::move(found); !e)
      co_return io::block_failed(e.error());
  }
  auto r = co_await send_status(stop);
  if (!r)
    co_return io::block_failed(r.error());
  co_return io::result<void>{};
}

template <host_controller H, io::timer_service T>
io::result<void> card<H, T>::enter() noexcept {
  if (!ready_)
    return std::unexpected(io::error::closed);
  if (busy_) {
    ++stats_.refused_busy;
    return std::unexpected(io::error::no_buffer_space);
  }
  if (exchanged_)
    return std::unexpected(io::error::not_found);
  busy_ = true;
  return {};
}

template <host_controller H, io::timer_service T>
task<io::result<void>> card<H, T>::run(request& q, io::cancel_token stop) {
  io::linked_cancel_source src(stop);
  typename T::deadline dl(*timers_, src.source(), timers_->now() + command_limit);
  q.token = src.token();
  q.response = {};
  q.status = {};
  co_await submit(*h_, q);
  q.token = {};
  if (q.status)
    co_return io::result<void>{};
  const io::error e = q.status.error();
  if (e == io::error::canceled && !stop.requested()) {
    ++stats_.command_timeouts; // the limit, not the caller
    lost_ = true;
    co_return std::unexpected(io::error::timed_out);
  }
  if (e == io::error::timed_out) {
    ++stats_.command_timeouts;
    lost_ = true;
  } else if (e == io::error::io_failure) {
    ++stats_.transfer_errors;
  } else if (e == io::error::not_connected) {
    ++stats_.removed;
    lost_ = true;
  }
  co_return std::unexpected(e);
}

template <host_controller H, io::timer_service T>
task<io::result<void>> card<H, T>::find_card(io::cancel_token stop) {
  if (h_->card_present()) {
    // Only the card that was given this address answers to it: one put in since has none.
    auto s =
        co_await command(cmd::send_status, std::uint32_t{info_.rca} << 16, response_type::r1, stop);
    if (stop.requested())
      co_return std::unexpected(io::error::canceled);
    if (s && state_of(*s) == card_state::tran) {
      lost_ = false;
      co_return io::result<void>{};
    }
  }
  auto r = co_await identify(stop);
  if (!r)
    co_return r;
  lost_ = false;
  ++stats_.reidentified;
  co_return r;
}

template <host_controller H, io::timer_service T>
task<io::result<std::uint32_t>> card<H, T>::command(std::uint8_t index, std::uint32_t arg,
                                                    response_type rt, io::cancel_token stop) {
  request& q = req_;
  q.cmd = {index, arg, rt};
  q.data = data_direction::none;
  q.blocks = 0;
  if (auto r = co_await run(q, stop); !r)
    co_return std::unexpected(r.error());
  co_return q.response[0];
}

template <host_controller H, io::timer_service T>
task<io::result<std::uint32_t>> card<H, T>::app_command(std::uint8_t index, std::uint32_t arg,
                                                        response_type rt, io::cancel_token stop) {
  auto a = co_await command(cmd::app_cmd, std::uint32_t{info_.rca} << 16, response_type::r1, stop);
  if (!a)
    co_return a;
  // ILLEGAL_COMMAND and COM_CRC_ERROR here are the previous command's (clear condition B).
  constexpr std::uint32_t previous = status::illegal_command | status::com_crc_error;
  if (!(*a & status::app_cmd) || (*a & status::errors & ~previous)) {
    ++stats_.status_errors;
    co_return std::unexpected(io::error::io_failure);
  }
  co_return co_await command(index, arg, rt, stop);
}

template <host_controller H, io::timer_service T>
task<io::result<std::uint32_t>> card<H, T>::send_status(io::cancel_token stop) {
  auto s =
      co_await command(cmd::send_status, std::uint32_t{info_.rca} << 16, response_type::r1, stop);
  if (s)
    if (auto r = check_tran(*s); !r)
      co_return std::unexpected(r.error());
  co_return s;
}

template <host_controller H, io::timer_service T>
task<io::result<void>> card<H, T>::finish_transfer(io::result<void> r, bool multi, bool write,
                                                   std::uint32_t expected, io::cancel_token stop) {
  if (!r && (r.error() == io::error::not_connected || r.error() == io::error::closed))
    co_return r;
  if (!r)
    ++stats_.recoveries;
  // The cleanup runs even if the caller canceled: the card must not be left mid-transfer.
  const io::cancel_token none{};
  (void)stop;
  if (r && multi) {
    auto s = co_await command(cmd::stop_transmission, 0, response_type::r1b, none);
    if (!s)
      r = std::unexpected(s.error());
    else if (*s & status::errors & ~expected) { // e.g. OUT_OF_RANGE found during the transfer
      ++stats_.status_errors;
      r = std::unexpected(io::error::io_failure);
    }
  } else if (!r) {
    // Where did the failure leave the card? CMD12 only if it is still in a data state (a
    // card back in the transfer state takes CMD12 as an illegal command).
    auto s =
        co_await command(cmd::send_status, std::uint32_t{info_.rca} << 16, response_type::r1, none);
    std::uint32_t said = s ? *s : 0;
    if (s && (state_of(*s) == card_state::data || state_of(*s) == card_state::rcv)) {
      auto stopped = co_await command(cmd::stop_transmission, 0, response_type::r1b, none);
      said |= stopped ? *stopped : 0;
    }
    // A block that the card cannot correct never comes, as from a card that is gone. This one
    // is there and says why.
    if (r.error() == io::error::timed_out && (said & status::card_ecc_failed)) {
      ++stats_.status_errors;
      r = std::unexpected(io::error::io_failure);
    }
  }
  if (!write && r)
    co_return r;
  const time::instant end = timers_->now() + write_limit;
  // Errors found while programming are reported once, in whichever status read comes
  // first, `prg` or not (clear condition C): every response counts.
  std::uint32_t seen = 0;
  for (;;) {
    auto s =
        co_await command(cmd::send_status, std::uint32_t{info_.rca} << 16, response_type::r1, none);
    if (s)
      seen |= *s & status::errors;
    if (s && state_of(*s) == card_state::tran && (*s & status::ready_for_data)) {
      if (r && seen != 0) {
        ++stats_.status_errors;
        r = std::unexpected(io::error::io_failure);
      }
      co_return r;
    }
    if (!s && s.error() == io::error::not_connected)
      co_return r ? io::result<void>(std::unexpected(s.error())) : r;
    if (timers_->now() >= end) {
      if (r) {
        ++stats_.busy_timeouts;
        r = std::unexpected(io::error::timed_out);
      }
      co_return r;
    }
    co_await io::pause_until(*timers_, timers_->now() + busy_poll, none);
  }
}

template <host_controller H, io::timer_service T>
task<io::result<void>> card<H, T>::read_cid(io::cancel_token stop) {
  info_ = {};
  if (!h_->card_present()) {
    ++stats_.removed;
    co_return std::unexpected(io::error::not_connected);
  }
  if (auto r = h_->set_bus_width(1); !r)
    co_return r;
  if (auto r = h_->set_clock(identification_hz); !r)
    co_return std::unexpected(r.error());
  if (auto r = co_await command(cmd::go_idle_state, 0, response_type::none, stop); !r)
    co_return std::unexpected(r.error());
  // CMD8: a version 2 card echoes the voltage and the pattern (4.3.13).
  auto c8 = co_await command(cmd::send_if_cond, if_cond_argument, response_type::r7, stop);
  if (c8) {
    if ((*c8 & 0xfff) != if_cond_argument) {
      ++stats_.status_errors;
      co_return std::unexpected(io::error::unsupported);
    }
    info_.version2 = true;
  } else if (c8.error() != io::error::timed_out) {
    co_return std::unexpected(c8.error());
  }
  // ACMD41 until busy is set (power-up done).
  const std::uint32_t arg = ocr::voltage_window | (info_.version2 ? ocr::ccs : 0);
  const time::instant end = timers_->now() + power_up_limit;
  for (;;) {
    auto o = co_await app_command(cmd::sd_send_op_cond, arg, response_type::r3, stop);
    if (!o) {
      // No answer to CMD8 nor to ACMD41: an empty slot without card detect, or an MMC card.
      if (o.error() == io::error::timed_out && !info_.version2)
        co_return std::unexpected(io::error::not_connected);
      co_return std::unexpected(o.error());
    }
    if (!(*o & ocr::voltage_32_34))
      co_return std::unexpected(io::error::unsupported);
    if (*o & ocr::busy) {
      info_.ocr = *o;
      break;
    }
    if (timers_->now() >= end) {
      ++stats_.command_timeouts;
      co_return std::unexpected(io::error::timed_out);
    }
    co_await io::pause_until(*timers_, timers_->now() + power_up_poll, stop);
    if (stop.requested())
      co_return std::unexpected(io::error::canceled);
  }
  info_.high_capacity = info_.version2 && (info_.ocr & ocr::ccs);
  if (auto r = co_await command(cmd::all_send_cid, 0, response_type::r2, stop); !r)
    co_return std::unexpected(r.error());
  info_.cid = req_.response;
  co_return io::result<void>{};
}

template <host_controller H, io::timer_service T>
task<io::result<void>> card<H, T>::identify(io::cancel_token stop) {
  auto found = co_await read_cid(stop);
  if (!found && (!ready_ || found.error() == io::error::canceled))
    co_return found;
  // The card in use, and no other, goes on: nothing is sent to another one from here.
  if (ready_ && (!found || info_.cid != cid_)) {
    exchanged_ = true;
    ++stats_.exchanged;
    co_return std::unexpected(io::error::not_found);
  }
  // CMD3: the card publishes its relative address; 0 is not one (4.2.2), so ask again.
  for (int i = 0; i < 3 && info_.rca == 0; ++i) {
    auto r = co_await command(cmd::send_relative_addr, 0, response_type::r6, stop);
    if (!r)
      co_return std::unexpected(r.error());
    // R6 (4.9.5): the address, then status bits 23, 22, 19 and 12:0 in bits 15:0.
    if (*r & r6_errors) {
      ++stats_.status_errors;
      co_return std::unexpected(io::error::io_failure);
    }
    info_.rca = static_cast<std::uint16_t>(*r >> 16);
  }
  if (info_.rca == 0) {
    ++stats_.status_errors;
    co_return std::unexpected(io::error::io_failure);
  }
  if (auto r =
          co_await command(cmd::send_csd, std::uint32_t{info_.rca} << 16, response_type::r2, stop);
      !r)
    co_return std::unexpected(r.error());
  info_.csd = req_.response;
  const auto csd = parse_csd(info_.csd);
  if (!csd || csd->capacity < block_bytes || (csd->structure == 1) != info_.high_capacity) {
    ++stats_.status_errors;
    co_return std::unexpected(io::error::io_failure);
  }
  info_.blocks = csd->capacity / block_bytes;
  auto sel =
      co_await command(cmd::select_card, std::uint32_t{info_.rca} << 16, response_type::r1b, stop);
  if (!sel)
    co_return std::unexpected(sel.error());
  if (auto r = check_r1(*sel); !r)
    co_return r;
  // Every SD memory card has a 4-bit bus (3.4).
  auto w = co_await app_command(cmd::set_bus_width, 2, response_type::r1, stop);
  if (!w)
    co_return std::unexpected(w.error());
  if (auto r = check_r1(*w); !r)
    co_return r;
  if (auto r = h_->set_bus_width(4); !r)
    co_return r;
  info_.bus_width = 4;
  if (!info_.high_capacity) {
    auto b = co_await command(cmd::set_blocklen, block_bytes, response_type::r1, stop);
    if (!b)
      co_return std::unexpected(b.error());
    if (auto r = check_r1(*b); !r)
      co_return r;
  }
  const std::uint32_t hz =
      csd->max_speed_hz < default_speed_hz ? csd->max_speed_hz : default_speed_hz;
  auto clk = h_->set_clock(hz);
  if (!clk)
    co_return std::unexpected(clk.error());
  info_.clock_hz = *clk;
  co_return io::result<void>{};
}

} // namespace vtr::sd

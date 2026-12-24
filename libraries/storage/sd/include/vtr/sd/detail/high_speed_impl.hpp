// The bodies of sd::high_speed_card's operations. Their declarations and contracts are in
// `../high_speed.hpp`, which includes this file at its end; included first, it includes
// high_speed.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/sd/high_speed.hpp> // IWYU pragma: keep

namespace vtr::sd {

template <host_controller H, io::timer_service T>
  requires high_speed_host<H>
task<io::result<void>> high_speed_card<H, T>::init(io::cancel_token stop) {
  if (card_.busy_) { // refused: nothing changes, the running request goes on
    ++card_.stats_.refused_busy;
    co_return std::unexpected(io::error::no_buffer_space);
  }
  card_.ready_ = false;
  card_.busy_ = true;
  const typename card<H, T>::in_use end(card_);
  auto r = co_await bring_up(stop);
  card_.hand_out(r.has_value());
  co_return r;
}

template <host_controller H, io::timer_service T>
  requires high_speed_host<H>
task<io::completion<std::size_t>>
high_speed_card<H, T>::read(std::uint64_t lba, std::uint32_t count, vtr::lease buffer,
                            io::cancel_token stop) {
  if (unsettled(stop)) {
    task<io::result<void>> settled = settle(stop);
    if (auto r = co_await std::move(settled); !r)
      co_return io::block_failed(r.error(), std::move(buffer));
  }
  const watch counted(*this);
  co_return co_await card_.read(lba, count, std::move(buffer), stop);
}

template <host_controller H, io::timer_service T>
  requires high_speed_host<H>
task<io::completion<std::size_t>> high_speed_card<H, T>::write(std::uint64_t lba, vtr::lease data,
                                                               io::cancel_token stop,
                                                               io::block_write how) {
  if (unsettled(stop)) {
    task<io::result<void>> settled = settle(stop);
    if (auto r = co_await std::move(settled); !r)
      co_return io::block_failed(r.error(), std::move(data));
  }
  const watch counted(*this);
  co_return co_await card_.write(lba, std::move(data), stop, how);
}

template <host_controller H, io::timer_service T>
  requires high_speed_host<H>
task<io::outcome<void>> high_speed_card<H, T>::check_idle(io::cancel_token stop) {
  if (unsettled(stop)) {
    task<io::result<void>> settled = settle(stop);
    if (auto r = co_await std::move(settled); !r)
      co_return io::block_failed(r.error());
  }
  co_return co_await card_.check_idle(stop);
}

template <host_controller H, io::timer_service T>
  requires high_speed_host<H>
void high_speed_card<H, T>::judge(std::uint64_t errors_before,
                                  std::uint64_t blocks_before) noexcept {
  if (errors() != errors_before) {
    if (high_ && ++bad_requests_ == errors_before_fall_back) {
      ++stats_.fallen_back;
      distrusted_ = card_.info_.cid;
      settled_ = false;
    }
  } else if (blocks() != blocks_before) {
    bad_requests_ = 0;
  }
}

template <host_controller H, io::timer_service T>
  requires high_speed_host<H>
task<io::result<void>> high_speed_card<H, T>::settle(io::cancel_token stop) {
  card_.busy_ = true;
  const typename card<H, T>::in_use end(card_);
  bool found = false;
  if (settled_ && card_.h_->card_present()) { // lost: is it still there, as it was?
    auto s = co_await card_.command(cmd::send_status, std::uint32_t{card_.info_.rca} << 16,
                                    response_type::r1, stop);
    found = s && state_of(*s) == card_state::tran;
  }
  io::result<void> r{};
  if (found) {
    card_.lost_ = false;
  } else if (stop.requested()) {
    r = std::unexpected(io::error::canceled);
  } else {
    r = co_await bring_up(stop);
    if (r)
      ++card_.stats_.reidentified;
  }
  co_return r;
}

template <host_controller H, io::timer_service T>
  requires high_speed_host<H>
task<io::result<void>> high_speed_card<H, T>::bring_up(io::cancel_token stop) {
  bool may_raise = card_.h_->has_high_speed();
  std::array<std::uint32_t, 4> failed{}; // the CID of a card whose switch failed
  for (;;) {
    settled_ = high_ = false;
    bad_requests_ = 0;
    // The card starts at default speed: identify() starts the clock again.
    if (auto r = card_.h_->set_high_speed(false); !r)
      co_return r;
    if (auto r = co_await card_.identify(stop); !r)
      co_return r;
    if (card_.info_.cid == failed) // and not one that was pulled meanwhile
      distrusted_ = failed;
    if (!may_raise || !has_switch_command(card_.info_.csd) || card_.info_.cid == distrusted_)
      break;
    const auto raised = co_await raise(stop);
    if (raised) {
      high_ = *raised;
      ++(high_ ? stats_.raised : stats_.refused);
      break;
    }
    if (stop.requested())
      co_return std::unexpected(io::error::canceled);
    ++stats_.failed;
    failed = card_.info_.cid;
    may_raise = false; // once more, and no third time for a card put in meanwhile
  }
  settled_ = true;
  card_.lost_ = false;
  co_return io::result<void>{};
}

template <host_controller H, io::timer_service T>
  requires high_speed_host<H>
task<io::result<bool>> high_speed_card<H, T>::raise(io::cancel_token stop) {
  // Asked, switched, and asked again at the new speed.
  constexpr std::uint32_t steps[] = {check_high_speed, switch_high_speed, check_high_speed};
  for (unsigned step = 0; step < 3; ++step) {
    if (step == 2) {
      co_await io::pause_until(*card_.timers_, card_.timers_->now() + switch_time, stop);
      if (stop.requested())
        co_return std::unexpected(io::error::canceled);
      if (auto r = card_.h_->set_high_speed(true); !r)
        co_return std::unexpected(r.error());
      const auto hz = card_.h_->set_clock(high_speed_hz);
      if (!hz)
        co_return std::unexpected(hz.error());
      card_.info_.clock_hz = *hz;
    }
    request& q = card_.req_;
    q.cmd = {cmd::switch_func, steps[step], response_type::r1};
    q.data = data_direction::read;
    q.blocks = 1;
    q.block_size = switch_status_bytes;
    q.buffer = vtr::lease::borrow(status_);
    auto r = co_await card_.run(q, stop);
    q.block_size = block_bytes;
    const vtr::lease got = std::move(q.buffer);
    if (r)
      r = card_.check_tran(q.response[0]);
    if (!r)
      co_return std::unexpected(r.error());
    if (got.size() != switch_status_bytes) { // a controller that lost data and said nothing
      ++card_.stats_.transfer_errors;
      co_return std::unexpected(io::error::io_failure);
    }
    if (!parse_switch_status(got.bytes().template first<switch_status_bytes>()).high_speed()) {
      if (step < 2)
        co_return false;
      ++card_.stats_.status_errors;
      co_return std::unexpected(io::error::io_failure);
    }
  }
  co_return true;
}

} // namespace vtr::sd

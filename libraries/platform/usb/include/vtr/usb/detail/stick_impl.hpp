// The bodies of usb::stick's member functions. Their declarations and contracts are in
// `../stick.hpp`, which includes this file at its end.
#pragma once

#include <vtr/usb/stick.hpp>

namespace vtr::usb {

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
bool stick<H, T, W>::connected(socket at, const device& found,
                               std::span<const std::byte> configuration) {
  if (now_ != state::none)
    return false;
  const auto function = msc::find_storage(configuration);
  if (!function)
    return false;
  dev_ = found;
  function_ = *function;
  at_ = at;
  now_ = state::plugged;
  ++came_;
  return true;
}

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
task<void> stick<H, T, W>::disconnected(socket at) {
  if (now_ == state::none || at != at_)
    co_return; // one that was given up
  leaving_ = true;
  while (users_ != 0)
    co_await io::pause_until(*timers_, timers_->now() + bus_poll, {});
  disk_.detach();
  now_ = state::none;
  leaving_ = false;
}

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
usb::wish stick<H, T, W>::wish() noexcept {
  // sockets asks again only once it has made the offers.
  const bool due = search_ == search::wished;
  search_ = due ? search::asked : search::over;
  return due ? usb::wish::offers : usb::wish::none;
}

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
void stick<H, T, W>::give_up() noexcept {
  if (now_ == state::none || leaving_)
    return;
  disk_.detach(); // panics if a request runs
  now_ = state::none;
  search_ = search::wished;
}

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
task<void> stick<H, T, W>::wait_for_offers(io::cancel_token stop) {
  // The limit is for a sockets that does not run.
  const time::instant enough = timers_->now() + request_limit;
  while (now_ == state::none && search_ != search::over && timers_->now() < enough &&
         !stop.requested())
    co_await io::pause_until(*timers_, timers_->now() + bus_poll, stop);
}

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
task<io::result<bool>> stick<H, T, W>::choose(io::cancel_token stop) {
  const in_use now(*this);
  auto start = disk_.start(dev_, function_, stop);
  const auto started = co_await std::move(start);
  if (leaving_)
    co_return std::unexpected(io::error::not_connected);
  if (!started)
    co_return std::unexpected(started.error());
  bool is_it = true;
  if constexpr (!std::same_as<W, any_stick>) {
    std::optional<io::error> failed;
    try {
      task<bool> asked = wanted_(disk_, at_);
      is_it = co_await std::move(asked);
    } catch (const vtr::io_failure& e) { // of the disk, perhaps before the pull is known
      failed = e.code();
    } catch (...) {
      if (!leaving_) {
        give_up();
        throw;
      }
    }
    if (failed) {
      auto pulled = explain(*failed);
      failed = co_await std::move(pulled);
    }
    if (leaving_ || failed == io::error::not_connected)
      co_return std::unexpected(io::error::not_connected);
    if (failed) {
      give_up();
      vtr::raise<vtr::io_failure>(*failed);
    }
  }
  if (is_it)
    now_ = state::open;
  else
    give_up();
  co_return is_it;
}

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
task<io::result<void>> stick<H, T, W>::find_medium(io::cancel_token stop) {
  if (finding_ || users_ != 0)
    co_return std::unexpected(io::error::no_buffer_space);
  struct finding {
    bool* on;
    explicit finding(bool& flag) noexcept : on(&flag) { *on = true; }
    finding(const finding&) = delete;
    finding& operator=(const finding&) = delete;
    ~finding() { *on = false; }
  } const guard(finding_);
  if (plugged() && now_ == state::open) {
    const in_use now(*this);
    const auto r = co_await disk_.find_medium(stop);
    if (leaving_)
      co_return std::unexpected(io::error::not_connected);
    co_return r;
  }
  for (;;) {
    if (now_ == state::none && search_ != search::over) {
      auto offers = wait_for_offers(stop);
      co_await std::move(offers);
    }
    if (stop.requested())
      co_return std::unexpected(io::error::canceled);
    if (!plugged())
      co_return std::unexpected(io::error::not_connected);
    auto one = choose(stop);
    const auto chosen = co_await std::move(one);
    if (!chosen)
      co_return std::unexpected(chosen.error());
    if (*chosen)
      co_return io::result<void>{};
  }
}

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
std::optional<io::error> stick<H, T, W>::refusal(io::cancel_token stop) const noexcept {
  if (stop.requested())
    return io::error::canceled;
  if (now_ != state::open || leaving_)
    return io::error::not_connected;
  return std::nullopt;
}

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
task<io::error> stick<H, T, W>::explain(io::error why) {
  const time::instant enough = timers_->now() + gone_limit;
  if (!leaving_ && why != io::error::not_connected && co_await disk_.present(gone_limit))
    co_return why;
  while (!leaving_ && why != io::error::not_connected && timers_->now() < enough)
    co_await io::pause_until(*timers_, timers_->now() + bus_poll, {});
  co_return leaving_ ? io::error::not_connected : why;
}

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
task<io::completion<std::size_t>> stick<H, T, W>::read(std::uint64_t lba, std::uint32_t count,
                                                       vtr::lease buffer, io::cancel_token stop) {
  if (const auto no = refusal(stop))
    co_return io::block_failed(*no, std::move(buffer));
  const in_use now(*this);
  io::error why{};
  try {
    co_return co_await disk_.read_blocks(lba, count, std::move(buffer), stop);
  } catch (const vtr::io_failure& e) {
    why = e.code();
  }
  why = co_await explain(why);
  vtr::raise<vtr::io_failure>(why);
}

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
task<io::completion<std::size_t>> stick<H, T, W>::write(std::uint64_t lba, vtr::lease data,
                                                        io::cancel_token stop,
                                                        io::block_write how) {
  if (const auto no = refusal(stop))
    co_return io::block_failed(*no, std::move(data));
  const in_use now(*this);
  io::error why{};
  try {
    co_return co_await disk_.write_blocks(lba, std::move(data), stop, how);
  } catch (const vtr::io_failure& e) {
    why = e.code();
  }
  why = co_await explain(why);
  vtr::raise<vtr::io_failure>(why);
}

template <host_controller H, io::timer_service T, class W>
  requires stick_choice<W, msc::disk<H, T>>
task<io::outcome<void>> stick<H, T, W>::empty_cache(io::cancel_token stop) {
  if (const auto no = refusal(stop))
    co_return io::block_failed(*no);
  const in_use now(*this);
  io::error why{};
  try {
    co_return co_await disk_.flush(stop);
  } catch (const vtr::io_failure& e) {
    why = e.code();
  }
  why = co_await explain(why);
  vtr::raise<vtr::io_failure>(why);
}

} // namespace vtr::usb

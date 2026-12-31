// What the two boards with a channel for each core have in common (board.hpp, testing/board.hpp):
// time_on_bus.hpp, and when the adapter works for the cores of a program and when it comes back.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/core/panic.hpp>
#include <vtr/hyperv/guest.hpp>
#include <vtr/hyperv/kept_lanes.hpp>
#include <vtr/hyperv_board/detail/time_on_bus.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

namespace vtr::hyperv::detail {

// A line that is put together without memory. What finds no room is left out.
class board_line {
public:
  void clear() noexcept { size_ = 0; }
  board_line& operator<<(std::string_view text) noexcept {
    for (const char each : text)
      if (size_ < text_.size())
        text_[size_++] = each;
    return *this;
  }
  board_line& operator<<(std::uint64_t number) noexcept {
    std::array<char, 20> digits;
    std::size_t first = digits.size();
    do
      digits[--first] = static_cast<char>('0' + number % 10);
    while ((number /= 10) != 0);
    return *this << std::string_view(digits.data() + first, digits.size() - first);
  }
  [[nodiscard]] std::string_view text() const noexcept { return {text_.data(), size_}; }

private:
  std::array<char, 1024> text_;
  std::size_t size_ = 0;
};

// One program's cores at a time have the adapter: from shares_out() to let_go().
class lanes_on_bus : public time_on_bus<kept_lanes> {
public:
  using time_on_bus::time_on_bus;

  // Throws: `out_of_space` without memory for the channels' records.
  void shares_out(const core_crew& all) {
    since_.reset();
    awaited_.reset();
    ends_ = false;
    cores_ = all.cores;
    card.shares_out(all);
  }

  // Once in each turn after card.take_lanes_back(): whether the adapter has ended and every other
  // core's frames are back. A second after its end the machine leaves the bus for those that the
  // host still has. The other cores need not turn for that: each has let go of its channel by
  // then. Where it has none the machine stays, whether the host answers or not; the first core's
  // own are for let_go().
  template <io::blocking_event_source Events>
  [[nodiscard]] bool lanes_back(Events& events) noexcept {
    ends_ = true;
    if (card.lanes_back())
      return true;
    if (!card.adapter_ended())
      return false;
    const time::instant now = vm().loop().now();
    if (!since_)
      since_ = now;
    if (now - *since_ < host_answers_within)
      return false;
    vm().needs_memory_back();
    leave(events);
    (void)events.poll(); // the adapter hears of it
    if (!card.lanes_back())
      panic("hv::lanes_board: the network ends while the host still has frames of it to send, and "
            "it did not let go of them when the machine left");
    return true;
  }

  // What the end of a lanes_adapter does, when all other cores have gone, or none came.
  template <io::blocking_event_source Events>
  void let_go(Events& events, const buffer_pool& frames) noexcept {
    if (!card.adapter_ended()) // it was to work, and the program did not begin
      card.take_lanes_back();
    while (!lanes_back(events))
      wait_for([this] { return card.lanes_back(); }, events);
    card.cores_left();
    time_on_bus::let_go(events, frames);
  }

  // As time_on_bus has it; which channel each core has, for each adapter that starts; and which
  // core an adapter has waited for, for so long that somebody will ask where the network is.
  [[nodiscard]] std::string_view news() noexcept {
    if (const std::string_view line = time_on_bus::news(); !line.empty())
      return line;
    if (const std::string_view line = slow_core(); !line.empty())
      return line;
    if (cores_ < 2 || !card.link_up() || card.adapters() == told_adapters_)
      return {};
    told_adapters_ = card.adapters();
    line_.clear();
    line_ << "network adapter: " << card.driver().further_channels() + 1 << " channels for "
          << cores_ << " cores; core:channel";
    for (std::size_t core = 0; core < cores_; ++core)
      line_ << " " << core << ":" << card.driver().channel_of(static_cast<std::uint16_t>(core));
    return line_.text();
  }
  // As time_on_bus, and it ends in time for the line about a slow core.
  template <io::blocking_event_source Events>
  void wait(Events& events, time::instant deadline) noexcept {
    const time::instant due =
        awaited_ && !told_awaited_ && !ends_ ? awaited_since_ + slow_after : deadline;
    time_on_bus::wait(events, due < deadline ? due : deadline);
  }
  // How many frames came and went on each core's channel since the board was made, and how many the
  // fullest has, in hundredths of what each has on average. Between two programs, for the cores of
  // the last one.
  [[nodiscard]] std::string_view shares() noexcept {
    std::uint64_t all = 0, most = 0;
    line_.clear();
    line_ << "network adapter: frames of each core:";
    for (std::size_t core = 0; core < cores_; ++core) {
      const std::uint64_t its = card.frames_of(core);
      line_ << " " << core << ":" << its;
      all += its;
      most = its > most ? its : most;
    }
    line_ << "; the fullest has " << (all == 0 ? 0 : most * cores_ * 100 / all) << "% of the mean";
    return line_.text();
  }

private:
  static constexpr time::duration slow_after = time::seconds(5);

  // Once for each wait. At a program's end whoever ends it says so itself.
  [[nodiscard]] std::string_view slow_core() noexcept {
    const std::optional<std::size_t> now_for = ends_ ? std::nullopt : card.waits_for();
    if (now_for != awaited_) {
      awaited_ = now_for;
      awaited_since_ = vm().loop().now();
      told_awaited_ = false;
    }
    if (!awaited_ || told_awaited_ || vm().loop().now() - awaited_since_ < slow_after)
      return {};
    told_awaited_ = true;
    line_.clear();
    line_ << "no network: the network adapter has waited 5 s for core " << *awaited_
          << ", whose program does not let its loop turn";
    return line_.text();
  }

  board_line line_;
  std::size_t cores_ = 0; // of the program that has the adapter, or had it last
  std::uint64_t told_adapters_ = 0;
  std::optional<time::instant> since_; // the adapter has ended, and the host has frames
  std::optional<std::size_t> awaited_; // the core that the adapter waits for, from the time below
  time::instant awaited_since_{};
  bool told_awaited_ = false;
  bool ends_ = false; // the program's cores are done with the adapter
};

} // namespace vtr::hyperv::detail

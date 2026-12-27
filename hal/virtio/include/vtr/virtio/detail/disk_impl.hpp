// What disk.hpp's virtio::disk is made of: the count of writes that it gives its driver, and the
// bodies of its member functions. Their declarations and contracts are in `../disk.hpp`, which
// includes this file at its end.
#pragma once

#include <vtr/virtio/disk.hpp>

namespace vtr::virtio {

namespace detail {

[[noreturn, gnu::cold, gnu::noinline]] inline void raise_disk_request_failure(io::error code) {
  if (code == io::error::timed_out)
    vtr::raise<vtr::io_failure>(disk_error::mute);
  if (code == io::error::closed)
    vtr::raise<vtr::state_conflict>(disk_error::off);
  io::raise_block_failure(code);
}
[[noreturn, gnu::cold, gnu::noinline]] inline void raise_disk_start_failure(blk_init_error why) {
  switch (to_errc(why)) {
  case vtr::errc::unsupported:
    vtr::raise<vtr::invalid_argument>(why);
  case vtr::errc::no_space:
    vtr::raise<vtr::out_of_space>(why);
  default:
    vtr::raise<vtr::io_failure>(why);
  }
}

// What the driver tells of the writes: which of them the disk may still have in its cache alone.
template <std::size_t QueueDepth>
struct write_account {
  static constexpr bool counts_writes = true;
  struct failures : io::block_failures {
    [[noreturn]] static void raise(io::error code) { raise_disk_request_failure(code); }
  };

  // Counts of the writes that the disk answered, and of those that a flush confirmed. They wrap
  // together.
  std::uint32_t written = 0, confirmed = 0;
  std::array<std::uint32_t, QueueDepth> covers{}; // a flush: `written` when it was sent
  bool lost = false; // the two differed when the disk was lost, and nobody was told

  void write_done() noexcept { ++written; }
  void flush_sent(std::uint16_t triple) noexcept { covers[triple] = written; }
  void flush_done(std::uint16_t triple) noexcept {
    if (static_cast<std::int32_t>(covers[triple] - confirmed) > 0)
      confirmed = covers[triple];
  }
  // By the program, whose own choice it was, or not.
  void switched_off(bool by_failure) noexcept {
    lost = lost || (by_failure && written != confirmed);
    written = confirmed = 0;
  }
  [[nodiscard]] bool tell_loss() noexcept { return std::exchange(lost, false); }
};

} // namespace detail

template <class Pc, io::timer_service T, std::size_t QueueDepth>
void disk<Pc, T, QueueDepth>::start(std::optional<pci::address> place, disk_options options) {
  VTR_ASSERT(options.valid());
  shutdown();
  place_ = place;
  options_ = options;
  gave_up_ = false;
  if (!place)
    vtr::raise<vtr::io_failure>(disk_error::nobody);
  bring_up();
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
void disk<Pc, T, QueueDepth>::bring_up() {
  function_.end(); // what a disk that was lost still has
  using found = typename function_type::found;
  switch (function_.open(*place_, is_disk)) {
  case found::ready:
    break;
  case found::absent:
    vtr::raise<vtr::io_failure>(pci::open_error::absent);
  case found::unusable:
    vtr::raise<vtr::invalid_argument>(disk_error::no_registers);
  case found::silent:
    gave_up_ = true;
    vtr::raise<vtr::io_failure>(blk_init_error::reset_timeout);
  }
  const auto& line = options_.interrupt;
  if (line && !function_.registers.set_msix(0, *line))
    vtr::raise<vtr::invalid_argument>(disk_error::no_interrupts);
  const auto rings = function_.take_memory(driver_type::memory_needed(queue_size));
  if (rings.empty())
    vtr::raise<vtr::out_of_space>(disk_error::no_memory);
  function_.begin_dma();
  const auto started = driver_.init(function_.registers, pc_->dma(), rings,
                                    {.queue_size = queue_size,
                                     .vector = line ? std::uint16_t{0} : no_vector,
                                     .max_transfer_bytes = options_.max_transfer_bytes},
                                    options_.time_limit);
  if (!started) {
    function_.end();
    detail::raise_disk_start_failure(started.error());
  }
  // The same entry for a changed configuration, which is how a disk without requests says that it
  // has given up (2.1.2). One that does not take it is found at its next request.
  if (line)
    (void)function_.registers.set_config_vector(0);
  look_at_ = timers_->now();
  look_due_ = false;
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
task<io::result<void>> disk<Pc, T, QueueDepth>::find_medium(io::cancel_token stop) {
  if (stop.requested())
    co_return std::unexpected(io::error::canceled);
  if (driver_.running() && !driver_.check())
    co_return io::result<void>{};
  if (!place_)
    co_return std::unexpected(io::error::not_connected);
  if (gave_up_)
    co_return std::unexpected(io::error::timed_out);
  try {
    bring_up();
  } catch (const vtr::failure& e) {
    co_return std::unexpected(e.code());
  }
  co_return io::result<void>{};
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
void disk<Pc, T, QueueDepth>::shutdown() noexcept {
  driver_.shutdown();
  function_.end();
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
bool disk<Pc, T, QueueDepth>::poll() noexcept {
  bool any = driver_.poll();
  if (options_.interrupt && driver_.running() &&
      driver_.next_deadline() == time::instant::max()) { // no requests
    // What woke the program may have been the disk that gave up. Its status costs an exit to the
    // hypervisor, so it is read at once, or at the end of the period when it was read lately.
    const time::instant now = timers_->now();
    look_due_ = now < look_at_;
    if (!look_due_) {
      look_at_ = now + idle_look_period;
      any = driver_.check() || any;
    }
  }
  if (!driver_.running())
    function_.end_dma();
  return any;
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
time::instant disk<Pc, T, QueueDepth>::next_deadline() noexcept {
  const time::instant requests = driver_.next_deadline();
  if (requests != time::instant::max() || !look_due_ || !driver_.running())
    return requests;
  return look_at_;
}

} // namespace vtr::virtio

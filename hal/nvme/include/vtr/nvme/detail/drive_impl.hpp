// What drive.hpp's nvme::drive is made of: the watch that it puts into its nvme::device, the
// device's registers, and the bodies of its member functions. Their declarations and contracts are
// in `../drive.hpp`, which includes this file at its end.
#pragma once

#include <vtr/nvme/drive.hpp>

namespace vtr::nvme {

namespace detail {

[[noreturn, gnu::cold, gnu::noinline]] inline void raise_request_failure(io::error code) {
  if (code == io::error::timed_out)
    vtr::raise<vtr::io_failure>(drive_error::mute);
  if (code == io::error::closed)
    vtr::raise<vtr::state_conflict>(drive_error::off);
  io::raise_block_failure(code);
}
[[noreturn, gnu::cold, gnu::noinline]] inline void raise_start_failure(init_error why) {
  if (why == init_error::ready_timeout)
    vtr::raise<vtr::io_failure>(drive_error::not_ready);
  switch (to_errc(why)) {
  case vtr::errc::unsupported:
    vtr::raise<vtr::invalid_argument>(why);
  case vtr::errc::no_space:
    vtr::raise<vtr::out_of_space>(why);
  default:
    vtr::raise<vtr::io_failure>(why);
  }
}

// What nvme::device tells of each command: since when it is out, and which writes the drive may
// still have in its cache alone. It has the queues' memory, which is given back in between the
// end of the drive's DMA and the return of those who waited for the drive.
template <io::timer_service T, std::size_t QueueDepth, class Drive>
struct request_watch {
  static constexpr bool watches = true;
  using owner = Drive;
  struct failures {
    static constexpr bool outcome(io::error) noexcept { return false; }
    [[noreturn]] static void raise(io::error code) { raise_request_failure(code); }
  };
  enum class command : std::uint8_t { none, flush, cached_write, other };

  T* timers = nullptr;
  time::duration limit{};
  time::instant look_at{}; // the next look at the drive's status, while `out` is not 0
  std::uint32_t out = 0;   // commands that were not answered
  // Counts of the writes that the drive answered, and of those that a flush confirmed. They wrap
  // together.
  std::uint32_t written = 0, confirmed = 0;
  bool lost = false; // the two differed when the drive was switched off
  bool by_interrupt = false;
  std::span<std::byte> memory{};
  std::array<time::instant, QueueDepth> sent{};
  std::array<std::uint32_t, QueueDepth> covers{}; // a flush: `written` when it was sent
  std::array<command, QueueDepth> commands{};

  [[nodiscard]] bool interrupts() const noexcept { return by_interrupt; }
  void submitted(std::uint16_t tag, bool flush, bool cached_write) noexcept {
    const time::instant now = timers->now();
    sent[tag] = now;
    covers[tag] = written;
    commands[tag] = flush ? command::flush : cached_write ? command::cached_write : command::other;
    if (out++ == 0)
      look_at = now + std::min(limit, status_period);
  }
  void answered(std::uint16_t tag, bool success) noexcept {
    const command was = std::exchange(commands[tag], command::none);
    --out;
    if (!success)
      return;
    if (was == command::cached_write)
      ++written;
    else if (was == command::flush && static_cast<std::int32_t>(covers[tag] - confirmed) > 0)
      confirmed = covers[tag];
  }
  // When the command that is out for longest reaches the limit.
  [[nodiscard]] time::instant first_limit() const noexcept {
    time::instant first = time::instant::max();
    for (std::size_t tag = 0; tag < QueueDepth; ++tag)
      if (commands[tag] != command::none && sent[tag] < first)
        first = sent[tag];
    return first == time::instant::max() ? first : first + limit;
  }
  // The drive is switched off, with its cache on the medium or not.
  void stopped(bool written_back) noexcept {
    lost = lost || (!written_back && written != confirmed);
    written = confirmed = 0;
    out = 0;
    commands.fill(command::none);
  }
  [[nodiscard]] bool tell_loss() noexcept { return std::exchange(lost, false); }
  void release_memory() noexcept {
    alloc::pages::deallocate(memory.data(), memory.size(), page_size);
    memory = {};
  }
};

// nvme::registers over a pci::opened.
template <class Opened>
class opened_registers {
public:
  opened_registers() noexcept = default;
  explicit opened_registers(const Opened& function) noexcept : function_(function) {}
  std::uint32_t read32(std::uint32_t at) const noexcept {
    return function_.template read<std::uint32_t>(at);
  }
  void write32(std::uint32_t at, std::uint32_t value) const noexcept {
    function_.template write<std::uint32_t>(at, value);
  }
  [[nodiscard]] std::uint64_t mapped() const noexcept { return function_.size(); }
  [[nodiscard]] pci::bar_addresses bus() const noexcept { return function_.bus(); }
  void start_dma() noexcept { function_.start_dma(); }
  void stop_dma() noexcept { function_.stop_dma(); }

private:
  Opened function_{};
};

} // namespace detail

// A start that runs. Its end undoes what was not finished, also when its frame is destroyed.
template <class Pc, io::timer_service T, std::size_t QueueDepth>
struct drive<Pc, T, QueueDepth>::attempt {
  explicit attempt(drive& of) noexcept : of_(&of) {
    of.starting_ = true;
    of.abandoned_ = false;
  }
  attempt(const attempt&) = delete;
  attempt& operator=(const attempt&) = delete;
  ~attempt() {
    of_->starting_ = false;
    if (!of_->dev_.running())
      of_->undo();
  }

private:
  drive* of_;
};

template <class Pc, io::timer_service T, std::size_t QueueDepth>
void drive<Pc, T, QueueDepth>::undo() noexcept {
  if (dev_.r_ != nullptr)
    (void)dev_.fail(init_error::absent);
  dev_.watch_.release_memory();
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
time::duration drive<Pc, T, QueueDepth>::limit_of(stage at) const noexcept {
  if (at > stage::enabling)
    return options_.time_limit;
  const unsigned units = dev_.caps().timeout_500ms;
  return time::milliseconds(500) * (units != 0 ? units : 1);
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
task<void> drive<Pc, T, QueueDepth>::start(std::optional<pci::address> place,
                                           drive_options options) {
  VTR_ASSERT(options.valid());
  if (starting_)
    vtr::raise<vtr::state_conflict>(drive_error::busy);
  shutdown();
  if (place != place_)
    before_ = {};
  place_ = place;
  options_ = options;
  gave_up_ = false;
  if (!place)
    vtr::raise<vtr::io_failure>(drive_error::nobody);
  task<ending> up = bring_up({});
  const ending end = co_await std::move(up);
  if (end != ending::runs)
    vtr::raise<vtr::state_conflict>(drive_error::off);
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
auto drive<Pc, T, QueueDepth>::bring_up(io::cancel_token stop) -> task<ending> {
  const attempt running(*this);
  auto& watch = dev_.watch_;
  registers_ = registers_type(pc_->open(
      *place_, {.bar = 0, .least = reg::doorbells * 2, .most = 64 * 1024, .before = before_}));
  before_ = registers_.bus();
  interrupts_ = pci::interrupt_kind::none;
  if (const auto& line = options_.interrupt) {
    interrupts_ = pc_->send_interrupts(*place_, line->address, line->data);
    if (interrupts_ == pci::interrupt_kind::none)
      vtr::raise<vtr::invalid_argument>(drive_error::no_interrupts);
  }
  watch.by_interrupt = interrupts_ != pci::interrupt_kind::none;
  watch.limit = options_.time_limit;
  constexpr std::size_t bytes = device_type::memory_needed;
  auto* const memory = static_cast<std::byte*>(alloc::pages::allocate(bytes, page_size));
  if (memory == nullptr)
    vtr::raise<vtr::out_of_space>(drive_error::no_memory);
  watch.memory = {memory, bytes};
  if (const auto begun =
          dev_.begin(registers_, pc_->dma(), watch.memory,
                     {.nsid = options_.nsid, .max_transfer_bytes = options_.max_transfer_bytes});
      !begun)
    detail::raise_start_failure(begun.error());

  stage at = stage::disabling;
  time::instant limit = timers_->now() + limit_of(at);
  for (;;) {
    const time::instant now = timers_->now(); // before the look, which so is the last one
    const stage before = at;
    const auto runs = dev_.go_on(at, watch.memory);
    if (!runs)
      detail::raise_start_failure(runs.error());
    if (*runs)
      co_return ending::runs;
    if (at != before)
      limit = now + limit_of(at);
    else if (now >= limit)
      detail::raise_start_failure(device_type::timeout_of(at));
    co_await io::pause_until(*timers_, now + time::milliseconds(1), stop);
    if (abandoned_)
      co_return ending::switched_off;
    if (stop.requested())
      co_return ending::canceled;
  }
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
task<io::result<void>> drive<Pc, T, QueueDepth>::find_medium(io::cancel_token stop) {
  if (dev_.running()) {
    if (well())
      co_return io::result<void>{};
    dev_.stop(io::error::io_failure);
  }
  if (starting_)
    co_return std::unexpected(io::error::no_buffer_space);
  if (!place_)
    co_return std::unexpected(io::error::not_connected);
  if (gave_up_)
    co_return std::unexpected(io::error::timed_out);
  ending end = ending::switched_off;
  std::optional<io::error> failed;
  task<ending> up = bring_up(stop);
  try {
    end = co_await std::move(up);
  } catch (const vtr::failure& e) {
    failed = e.code();
  }
  if (failed) {
    gave_up_ = failed == io::error::timed_out;
    co_return std::unexpected(*failed);
  }
  if (end == ending::runs)
    co_return io::result<void>{};
  co_return std::unexpected(end == ending::canceled ? io::error::canceled : io::error::closed);
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
void drive<Pc, T, QueueDepth>::shutdown() noexcept {
  if (starting_) {
    abandoned_ = true;
    undo();
  } else {
    dev_.shutdown();
  }
}

// Whether the drive is there, has no failure of its own and is what was started.
template <class Pc, io::timer_service T, std::size_t QueueDepth>
bool drive<Pc, T, QueueDepth>::well() noexcept {
  const std::uint32_t status = registers_.read32(reg::csts); // a missing drive reads all ones
  return (status & (csts_bits::ready | csts_bits::fatal)) == csts_bits::ready;
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
bool drive<Pc, T, QueueDepth>::poll() noexcept {
  if (!dev_.running())
    return false;
  const bool any = dev_.poll();
  if (!dev_.running())
    return any;
  if (any && interrupts_ == pci::interrupt_kind::msi) {
    // One message covers all answers until the queue is empty. An answer that came as the queue
    // was being emptied sent none: opening the mask sends it (Base 3.1.4.2 and 3.1.4.3).
    registers_.write32(reg::intms, 1);
    registers_.write32(reg::intmc, 1);
  }
  auto& watch = dev_.watch_;
  if (watch.out == 0)
    return any;
  const time::instant now = timers_->now();
  if (now < watch.look_at)
    return any;
  const time::instant limit = watch.first_limit();
  if (!well()) {
    dev_.stop(io::error::io_failure);
    return true;
  }
  if (now >= limit) {
    dev_.stop(io::error::timed_out);
    return true;
  }
  watch.look_at = std::min(now + status_period, limit);
  return any;
}

template <class Pc, io::timer_service T, std::size_t QueueDepth>
time::instant drive<Pc, T, QueueDepth>::next_deadline() noexcept {
  const auto& watch = dev_.watch_;
  if (!dev_.running() || watch.out == 0)
    return time::instant::max();
  return interrupts_ != pci::interrupt_kind::none ? watch.look_at : timers_->now() + poll_period;
}

} // namespace vtr::nvme

// The bodies of i2s.hpp's i2s_transmitter (the contract is there).
//
// Where a write is: in `queue_`, then `armed_` (the loader has its address), then `playing_`.
// The chip moves the armed one on by itself, so each step first asks whether it has. Two moments
// cannot be told from their registers alone and get a second look: the player has just ended and
// the loader does not run yet (follow() disarms it and asks again), and the state machine has
// seen an empty FIFO but not said so yet (take_dry() waits those few cycles).
#pragma once

#include <vtr/rp2350/i2s.hpp> // IWYU pragma: keep

namespace vtr::rp2350 {

namespace detail {
// Single instructions that are forced while the state machine stands still. Each has both clocks
// low as its side-set.
inline constexpr pio::sideset i2s_clocks{2, false, false};
inline constexpr std::uint16_t i2s_osr_zeros =
    pio::detail::one(pio::assembler(i2s_clocks).mov(pio::mov_dst::osr, pio::mov_src::null, {0, 0}));
inline constexpr std::uint16_t i2s_osr_ones =
    pio::detail::one(pio::assembler(i2s_clocks)
                         .mov(pio::mov_dst::osr, pio::mov_op::invert, pio::mov_src::null, {0, 0}));
inline constexpr std::uint16_t i2s_out_data =
    pio::detail::one(pio::assembler(i2s_clocks).out(pio::out_dst::pins, 1, {0, 0}));
inline constexpr std::uint16_t i2s_drive_data =
    pio::detail::one(pio::assembler(i2s_clocks).out(pio::out_dst::pindirs, 1, {0, 0}));
inline constexpr std::uint16_t i2s_drive_clocks =
    pio::detail::one(pio::assembler(i2s_clocks).set(pio::set_dst::pindirs, 3, {0, 0}));
inline constexpr unsigned samples_per_frame = 2;
// So many frames of zeros without one more sample from the memory, and the stream is broken: 2 ms
// at 48 kHz.
inline constexpr unsigned most_zeros = 100;

inline constexpr std::array<std::uintptr_t, 3> pio_bases{base::pio0, base::pio1, base::pio2};
} // namespace detail

// --- the awaiter's policy ---------------------------------------------------------------------

template <regs::bus B, class Addresses, std::size_t Depth>
auto i2s_transmitter<B, Addresses, Depth>::write_ops::finish(i2s_transmitter&, slot& op) noexcept
    -> result_type {
  i2s::result<void> status{};
  if (op.result < 0)
    status = std::unexpected(static_cast<i2s::error>(-op.result));
  return {status, op.payload.transferred, op.payload.discontinuity, std::move(op.buffer)};
}

template <regs::bus B, class Addresses, std::size_t Depth>
auto i2s_transmitter<B, Addresses, Depth>::write_ops::fail(io::error why,
                                                           vtr::lease&& buffer) noexcept
    -> result_type {
  return {std::unexpected(why == io::error::no_buffer_space ? i2s::error::no_buffer_space
                          : why == io::error::canceled      ? i2s::error::canceled
                          : why == io::error::closed        ? i2s::error::stopped
                                                            : i2s::error::invalid_argument),
          0, false, std::move(buffer)};
}

// --- the port ---------------------------------------------------------------------------------

template <regs::bus B, class Addresses, std::size_t Depth>
i2s::result<typename i2s_transmitter<B, Addresses, Depth>::port>
i2s_transmitter<B, Addresses, Depth>::open(const i2s::stream_config& config) noexcept {
  if (auto good = i2s::check_config(config); !good)
    return std::unexpected(good.error());
  const auto clock = pio::i2s_clock_for(wires_.sys_hz, config);
  if (!clock)
    return std::unexpected(i2s::error::unsupported);
  if (open_ || pio_->enabled(wires_.state_machine) || player_runs() ||
      dma_->state(wires_.loader) == dma_state::running ||
      !pio_->load(pio::i2s_program(i2s::slot_bits(config), config.sample_bits), wires_.offset))
    return std::unexpected(i2s::error::in_use);
  stream_ = config;
  clock_ = *clock;
  if (!configure()) {
    pio_->unload(pio::detail::i2s_template, wires_.offset);
    return std::unexpected(i2s::error::fault);
  }
  silence();
  for (const std::uint16_t instruction :
       {detail::i2s_osr_ones, detail::i2s_drive_data, detail::i2s_drive_clocks})
    pio_->exec(wires_.state_machine, instruction);
  dma_->enable_interrupt(wires_.player, true);
  open_ = true;
  after_fault_ = broken_ = false;
  return port(this);
}

template <regs::bus B, class Addresses, std::size_t Depth>
void i2s_transmitter<B, Addresses, Depth>::close() noexcept {
  stop_stream();
  dma_->enable_interrupt(wires_.player, false);
  pio_->unload(pio::detail::i2s_template, wires_.offset);
  open_ = false;
}

template <regs::bus B, class Addresses, std::size_t Depth>
io::result<bool> i2s_transmitter<B, Addresses, Depth>::submit(slot& op) noexcept {
  if (!open_)
    return std::unexpected(io::error::closed);
  const std::uint32_t samples = op.buffer.size() / sample_size();
  if (!i2s::check_write(stream_, op.buffer.size()) || samples > dma_regs::count_max ||
      addresses_(op.buffer.bytes().data(), op.buffer.size()) % sample_size() != 0)
    return std::unexpected(io::error::invalid_argument);
  op.payload = {};
  op.payload.samples = samples;
  op.payload.epoch = epoch_;
  queue_.push(op);
  return false;
}

// --- the event source ---------------------------------------------------------------------------

template <regs::bus B, class Addresses, std::size_t Depth>
bool i2s_transmitter<B, Addresses, Depth>::poll() noexcept {
  // Before anything is looked at: an end after this look raises the line again.
  if (open_)
    dma_->acknowledge(wires_.player);
  bool any = false;
  for (;;) {
    if (finish_stopped() ||
        queue_.complete_canceled(-static_cast<std::int64_t>(i2s::error::canceled))) {
      any = true;
      continue;
    }
    const progress made = step();
    if (made == progress::none)
      return any;
    any = any || made == progress::completed;
  }
}

template <regs::bus B, class Addresses, std::size_t Depth>
auto i2s_transmitter<B, Addresses, Depth>::step() noexcept -> progress {
  if (playing_.op == nullptr) {
    if (broken_)
      return fail();
    const taken next = take_next();
    if (next.op == nullptr)
      return progress::none;
    begin(next);
    arm_next();
    return progress::moved;
  }
  if (pio_->take_flags(wires_.state_machine).tx_over) // a full FIFO dropped a sample
    broken_ = true;
  // Asked before the loader is: an error stops both channels, and then it is certain which write
  // the player had.
  const bool error = halted();
  if (armed_.op != nullptr && loader_ran())
    return advance();
  if (error || broken_)
    return fail();
  if (playing_.op->payload.cancel && !playing_.cut)
    return cut();
  if (armed_.op != nullptr && armed_.op->payload.cancel)
    return drop_armed();
  if (!player_runs())
    return halted() ? progress::moved : step_end(); // an error since the last look: look again
  if ((pio_->irq_flags() & flag()) != 0)
    return starved();
  if (armed_.op == nullptr && !queue_.empty() && !playing_.cut) {
    arm_next();
    return progress::moved;
  }
  return progress::none;
}

// The state machine played a frame of zeros although `playing_` has not ended: memory that did not
// answer in time, a channel that does not go on, or a FIFO that is left with half a frame. This is
// the bound of the last two.
template <regs::bus B, class Addresses, std::size_t Depth>
auto i2s_transmitter<B, Addresses, Depth>::starved() noexcept -> progress {
  pio_->clear_irq(flag());
  const std::uint32_t went = copied(playing_);
  if (went != playing_.starved_at) {
    playing_.starved_at = went;
    playing_.zeros = 0;
    mark_gap();
  } else if (++playing_.zeros == detail::most_zeros) {
    broken_ = true;
    return progress::moved;
  }
  return progress::none;
}

// The player has copied all of `playing_`; its last frames may still be in the FIFO.
template <regs::bus B, class Addresses, std::size_t Depth>
auto i2s_transmitter<B, Addresses, Depth>::step_end() noexcept -> progress {
  if (armed_.op != nullptr || !queue_.empty())
    return follow();
  if ((pio_->irq_flags() & flag()) == 0)
    return progress::none;
  if (pio_->tx_level(wires_.state_machine) != 0)
    return starved();
  pio_->clear_irq(flag());
  watch_for_dry(false);
  dry_ = true;
  const taken ended = std::exchange(playing_, {});
  complete(ended, {});
  return progress::completed;
}

// The chip went on to the armed write by itself.
template <regs::bus B, class Addresses, std::size_t Depth>
auto i2s_transmitter<B, Addresses, Depth>::advance() noexcept -> progress {
  const taken ended = std::exchange(playing_, std::exchange(armed_, {}));
  arm_next();
  complete(ended, {});
  return progress::completed;
}

// It did not, as the next write came or was armed too late for that: by hand. The FIFO may still
// hold enough for nobody to hear it.
template <regs::bus B, class Addresses, std::size_t Depth>
auto i2s_transmitter<B, Addresses, Depth>::follow() noexcept -> progress {
  if (armed_.op != nullptr) {
    if (!dma_->disarm(wires_.loader)) {
      broken_ = true;
      return progress::moved;
    }
    if (loader_ran())
      return advance();
  }
  const taken ended = playing_;
  begin(take_next());
  arm_next();
  complete(ended, {});
  return progress::completed;
}

// A cancel of the write that plays: it ends with the frame that the player is in.
template <regs::bus B, class Addresses, std::size_t Depth>
auto i2s_transmitter<B, Addresses, Depth>::cut() noexcept -> progress {
  if (!dma_->disarm(wires_.loader)) {
    broken_ = true;
    return progress::moved;
  }
  if (armed_.op != nullptr && loader_ran())
    return advance();
  if (!dma_->abort(static_cast<std::uint16_t>(1u << wires_.player))) {
    broken_ = true;
    return progress::moved;
  }
  playing_.cut = true;
  std::uint32_t went = copied(playing_);
  if (went % detail::samples_per_frame != 0) { // the frame's right sample, for the FIFO's order
    broken_ = !copy(playing_.address + went * sample_size(), 1);
    ++went;
  }
  if (!whole_frames())
    broken_ = true;
  playing_.samples = went;
  if (went != 0)
    return progress::moved;
  watch_for_dry(false); // zeros are right from here on
  const taken ended = std::exchange(playing_, {});
  complete(ended, {});
  return progress::completed;
}

template <regs::bus B, class Addresses, std::size_t Depth>
auto i2s_transmitter<B, Addresses, Depth>::drop_armed() noexcept -> progress {
  if (!dma_->disarm(wires_.loader)) {
    broken_ = true;
    return progress::moved;
  }
  if (loader_ran())
    return advance();
  taken gone = std::exchange(armed_, {});
  gone.samples = 0;
  complete(gone, i2s::error::canceled);
  return progress::completed;
}

// A bus error, or a channel that does not do as it is told. The writes behind this one stay, and
// the next step starts the stream anew with them.
template <regs::bus B, class Addresses, std::size_t Depth>
auto i2s_transmitter<B, Addresses, Depth>::fail() noexcept -> progress {
  taken ended = std::exchange(playing_, {});
  if (ended.op != nullptr)
    ended.samples = copied(ended) / detail::samples_per_frame * detail::samples_per_frame;
  silence();
  broken_ = false;
  after_fault_ = true;
  if (ended.op == nullptr)
    return progress::moved;
  ++faults_;
  complete(ended, i2s::error::fault);
  return progress::completed;
}

// What stop() ended, one a call.
template <regs::bus B, class Addresses, std::size_t Depth>
bool i2s_transmitter<B, Addresses, Depth>::finish_stopped() noexcept {
  const auto stopped = -static_cast<std::int64_t>(i2s::error::stopped);
  for (taken* const one : {&playing_, &armed_})
    if (one->op != nullptr && one->op->payload.epoch != epoch_) {
      const taken ended = std::exchange(*one, {});
      ended.op->payload.transferred = ended.op->payload.done * sample_size();
      queue_.complete(ended.id, stopped);
      return true;
    }
  io::op_id id{};
  const slot* const op = queue_.front(id);
  if (op == nullptr || op->payload.epoch == epoch_)
    return false;
  queue_.pop();
  queue_.complete(id, stopped);
  return true;
}

// --- a write's way ------------------------------------------------------------------------------

template <regs::bus B, class Addresses, std::size_t Depth>
auto i2s_transmitter<B, Addresses, Depth>::take_next() noexcept -> taken {
  if (armed_.op != nullptr)
    return std::exchange(armed_, {});
  io::op_id id{};
  slot* const op = queue_.front(id);
  if (op == nullptr || op->payload.cancel || op->payload.epoch != epoch_)
    return {};
  queue_.pop();
  return {op, id, addresses_(op->buffer.bytes().data(), op->buffer.size()), op->payload.samples,
          false};
}

// The player starts on `next` at once, and the clocks if they do not run.
template <regs::bus B, class Addresses, std::size_t Depth>
void i2s_transmitter<B, Addresses, Depth>::begin(taken next) noexcept {
  playing_ = next;
  // Nothing is armed. A loader that still were would run once more at the end, past its block.
  if (!dma_->disarm(wires_.loader) || !copy(next.address, next.samples)) {
    broken_ = true;
    return;
  }
  bool there = false;
  for (unsigned i = 0; i < max_polls && !there; ++i)
    there = pio_->tx_level(wires_.state_machine) >= detail::samples_per_frame || !player_runs();
  broken_ = !there;
  bool gap = false;
  if (running_) {
    gap = take_dry() || dry_;
  } else {
    gap = after_fault_;
    after_fault_ = false;
    start_clocks();
  }
  if (gap)
    mark_gap();
  dry_ = false;
  watch_for_dry(true);
}

template <regs::bus B, class Addresses, std::size_t Depth>
void i2s_transmitter<B, Addresses, Depth>::arm_next() noexcept {
  if (broken_ || playing_.op == nullptr)
    return;
  const taken next = take_next();
  if (next.op == nullptr)
    return;
  armed_ = next;
  dma_config loads;
  loads.write = static_cast<std::uint32_t>(base::dma) +
                dma_regs::ch(wires_.player, dma_regs::al3_trans_count);
  loads.count = 2;
  loads.size = dma_size::word;
  loads.ring_bits = 3; // back to the count after the address
  loads.high_priority = true;
  loads.read = addresses_(block_.data(), sizeof(block_));
  if (!dma_->disarm(wires_.loader)) {
    broken_ = true;
    return;
  }
  block_ = {next.samples, next.address, 0, 0};
  barrier::dma_wmb();
  broken_ = !dma_->arm(wires_.loader, loads).has_value();
}

template <regs::bus B, class Addresses, std::size_t Depth>
void i2s_transmitter<B, Addresses, Depth>::complete(const taken& ended, i2s::error why) noexcept {
  detail::i2s_payload& state = ended.op->payload;
  if (why == i2s::error{} && ended.samples < state.samples)
    why = i2s::error::canceled;
  state.transferred = ended.samples * sample_size();
  queue_.complete(ended.id, -static_cast<std::int64_t>(why));
}

template <regs::bus B, class Addresses, std::size_t Depth>
void i2s_transmitter<B, Addresses, Depth>::mark_gap() noexcept {
  playing_.op->payload.discontinuity = true;
  ++gaps_;
}

// --- the DMA ------------------------------------------------------------------------------------

// Whether the loader has run since it was armed. A run of it is two words long.
template <regs::bus B, class Addresses, std::size_t Depth>
bool i2s_transmitter<B, Addresses, Depth>::loader_ran() noexcept {
  for (unsigned i = 0; i < max_polls; ++i)
    if (const dma_state now = dma_->state(wires_.loader); now != dma_state::running)
      return now == dma_state::done;
  broken_ = true;
  return false;
}

// The samples of `of` that the player has copied. It reads in the order of the addresses; when it
// has gone on to something else, all.
template <regs::bus B, class Addresses, std::size_t Depth>
std::uint32_t i2s_transmitter<B, Addresses, Depth>::copied(const taken& of) noexcept {
  const std::uint32_t went = dma_->read_address(wires_.player) - of.address;
  return went > of.samples * sample_size() ? of.samples : went / sample_size();
}

template <regs::bus B, class Addresses, std::size_t Depth>
bool i2s_transmitter<B, Addresses, Depth>::copy(std::uint32_t address,
                                                std::uint32_t samples) noexcept {
  dma_config to_fifo;
  to_fifo.read = address;
  to_fifo.write = static_cast<std::uint32_t>(detail::pio_bases[wires_.block]) + pio::regs_::txf0 +
                  4u * wires_.state_machine;
  to_fifo.count = samples;
  to_fifo.size = sample_size() == 2 ? dma_size::half : dma_size::word;
  to_fifo.incr_write = false;
  to_fifo.treq = dreq::pio_tx(wires_.block, wires_.state_machine);
  to_fifo.chain_to = wires_.loader;
  to_fifo.high_priority = true;
  barrier::dma_wmb(); // the samples, before the start
  return dma_->start(wires_.player, to_fifo).has_value();
}

// Whether the player and the loader stand still. A lease goes back after this, and a channel that
// still read it would play what somebody else writes there.
template <regs::bus B, class Addresses, std::size_t Depth>
void i2s_transmitter<B, Addresses, Depth>::halt_copies() noexcept {
  if (!dma_->abort(static_cast<std::uint16_t>(1u << wires_.player | 1u << wires_.loader)))
    panic("rp2350 i2s: the DMA does not stop; the memory of the sound cannot be given back");
}

// Whether the FIFO and the state machine have as many left samples as right ones, whatever the DMA
// says of its way. It waits for the player's last sample, and for half a frame at the most: in the
// right half the state machine holds none that the FIFO lacks.
template <regs::bus B, class Addresses, std::size_t Depth>
bool i2s_transmitter<B, Addresses, Depth>::whole_frames() noexcept {
  const auto in_right_half = [this] {
    const unsigned at = pio_->pc(wires_.state_machine) - wires_.offset;
    return at >= pio::i2s_program_at::right_low_bits && at <= pio::i2s_program_at::right_count;
  };
  for (unsigned i = 0; i < max_polls; ++i) {
    if (player_runs() || !in_right_half())
      continue;
    const std::uint32_t level = pio_->tx_level(wires_.state_machine);
    if (in_right_half())
      return level % detail::samples_per_frame == 0;
  }
  return false;
}

// --- the state machine ---------------------------------------------------------------------------

template <regs::bus B, class Addresses, std::size_t Depth>
bool i2s_transmitter<B, Addresses, Depth>::configure() noexcept {
  pio::sm_config how;
  how.clkdiv_int = clock_.whole;
  how.clkdiv_frac = clock_.part;
  how.status_sel = 0;                       // all ones while the TX FIFO holds fewer than
  how.status_n = detail::samples_per_frame; // these
  how.out_shift_right = false;
  how.join_tx = true;
  how.out_base = wires_.data_pin;
  how.out_count = 1;
  how.set_base = wires_.clock_pin;
  how.set_count = 2;
  how.sideset_base = wires_.clock_pin;
  return pio_->configure(wires_.state_machine, how, pio::detail::i2s_template, wires_.offset)
      .has_value();
}

template <regs::bus B, class Addresses, std::size_t Depth>
void i2s_transmitter<B, Addresses, Depth>::start_clocks() noexcept {
  // A stop in the middle leaves counts in X and Y, which the program sets before it asks for them.
  pio_->exec(wires_.state_machine, detail::i2s_osr_zeros);
  pio_->jump(wires_.state_machine, wires_.offset + pio::i2s_program_at::rest);
  pio_->clear_irq(flag());
  pio_->enable(1u << wires_.state_machine);
  running_ = true;
}

// Nothing moves any more: the clocks, the two channels, and what was in the FIFO is gone. The
// wires are low.
template <regs::bus B, class Addresses, std::size_t Depth>
void i2s_transmitter<B, Addresses, Depth>::silence() noexcept {
  pio_->disable(1u << wires_.state_machine);
  pio_->exec(wires_.state_machine, detail::i2s_osr_zeros);
  pio_->exec(wires_.state_machine, detail::i2s_out_data);
  halt_copies();
  pio_->clear_fifos(wires_.state_machine);
  (void)pio_->take_flags(wires_.state_machine);
  watch_for_dry(false);
  pio_->clear_irq(flag());
  running_ = dry_ = false;
}

// What was pending belongs to the old epoch, and poll() completes it (never this call, which a
// task makes).
template <regs::bus B, class Addresses, std::size_t Depth>
void i2s_transmitter<B, Addresses, Depth>::stop_stream() noexcept {
  if (running_) {
    pio_->disable(1u << wires_.state_machine);
    const bool in_armed = armed_.op != nullptr && loader_ran();
    halt_copies();
    std::uint32_t unheard = pio_->tx_level(wires_.state_machine);
    const auto settle = [&unheard](const taken& one, std::uint32_t went) {
      const std::uint32_t lost = went < unheard ? went : unheard;
      unheard -= lost;
      one.op->payload.done = (went - lost) / detail::samples_per_frame * detail::samples_per_frame;
    };
    if (in_armed)
      settle(armed_, copied(armed_));
    if (playing_.op != nullptr)
      settle(playing_, in_armed ? playing_.samples : copied(playing_));
  }
  silence();
  after_fault_ = broken_ = false;
  ++epoch_;
}

// Whether the state machine has played a frame of zeros since the flag was last cleared, or is
// about to although the FIFO is filled by now: it had asked before.
template <regs::bus B, class Addresses, std::size_t Depth>
bool i2s_transmitter<B, Addresses, Depth>::take_dry() noexcept {
  for (unsigned i = 0; i < max_polls; ++i) {
    const unsigned at = pio_->pc(wires_.state_machine) - wires_.offset;
    if (at < pio::i2s_program_at::decide || at > pio::i2s_program_at::dry)
      break;
  }
  const bool dry = (pio_->irq_flags() & flag()) != 0;
  if (dry)
    pio_->clear_irq(flag());
  return dry;
}

template <regs::bus B, class Addresses, std::size_t Depth>
void i2s_transmitter<B, Addresses, Depth>::watch_for_dry(bool on) noexcept {
  if (on != watching_)
    pio_->enable_irq_line(flag(), on);
  watching_ = on;
}

} // namespace vtr::rp2350

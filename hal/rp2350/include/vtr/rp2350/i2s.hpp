// I2S on an RP2350: an i2s::controller that plays, made of one PIO state machine
// (i2s_program.hpp) and two DMA channels. It gives the clocks; there is no capture and no other
// format. Decision 0278.
//
// How a stream goes on without the processor. One channel, the player, copies a lease's samples
// into the state machine's FIFO. When it is through it starts the second, the loader, which
// copies {count, address} of the next lease into the player's registers and so starts it again,
// some ten cycles later. The FIFO holds four frames, so the next lease follows without a gap.
// The loader reads a block of two such pairs, and the second is {0, 0}: an address of 0 starts
// nothing (datasheet 12.6.3.1). **So a program that is late is heard as silence, and no channel
// ever reads past a lease**: neither the memory behind it nor the last lease again.
//
// What a program sees:
//   - Writes that are queued follow each other bit by bit.
//   - A write completes when its frames have left the lease: the last write of a queue when its
//     last frame has been played, one that another follows up to four frames before that.
//   - One that came too late has `discontinuity`, and `gaps()` counts it. The clocks run on
//     meanwhile, with zeros.
//   - A bus error (a lease that the DMA cannot read) is `fault` for that write; the stream stops,
//     and the next write starts it anew, with `discontinuity`.
//   - stop() ends the clocks and the DMA before it returns, whatever plays. All three wires are
//     low then, within one cycle of each other for the two clocks. A sound that begins at once
//     after it begins after a rest of 16 bit clocks, 10 us at 48 kHz, which the PIO program makes.
//   - A cancel waits for the end of the frame's left half at the most, 10 us at 48 kHz.
//
// The clocks are this block's own, so a write takes as long as its frames. One whose samples do
// not come for 100 frames, 2 ms at 48 kHz, ends with `fault`. **A DMA that cannot be stopped is a
// panic**: the lease would go back while the chip still reads it.
//
// The caller gives the pins to the PIO block after open(), when they are low, and takes the block
// and the DMA out of their resets before. `interrupts`: the lines DMA_IRQ_0 and PIOx_IRQ_0, which
// must be able to end the processor's sleep, are up while poll() has something to do.
//
// Assumed, and to be seen on the chip. Only a cancel needs either:
//   - A new start sets a channel's count of data requests right, also after an abort. The data
//     sheet does not say when the count is cleared, but for a write to CHx_DBG_CTDREQ (12.6.10).
//     On an RP2350 A2 each trigger was seen to clear it (7 December 2026,
//     linusakesson.net/programming/rp2350/dreq.php); a start after an abort was not among them.
//   - READ_ADDR after an abort counts the samples that have arrived in the FIFO.
// If one were wrong, samples would be lost, and an odd number of them would exchange left and
// right. The driver sees that (a write into a full FIFO, a sample without its other side): the
// write that plays ends with `fault`, and the next one begins on the right side.
//
// Context: one core; no call is for an interrupt handler. Nothing here allocates.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/barrier/dma.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/i2s/i2s.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/dma.hpp>
#include <vtr/rp2350/i2s_program.hpp>
#include <vtr/rp2350/pio.hpp>
#include <vtr/rp2350/rp2350.hpp>

namespace vtr::rp2350 {

// What a transmitter uses of the chip.
struct i2s_wiring {
  std::uint32_t sys_hz = 0;       // the processor's clock, which PIO runs at
  std::uint8_t data_pin = 0;      // the wire to the amplifier's DIN
  std::uint8_t clock_pin = 0;     // to its BCLK; the word clock, LRC, is on the GPIO after it
  std::uint8_t block = 0;         // which PIO, 0 to 2
  std::uint8_t state_machine = 0; // 0 to 3
  std::uint8_t offset = 0;        // where its 26 instructions go
  std::uint8_t player = 0;        // the two DMA channels
  std::uint8_t loader = 1;
};

namespace detail {
struct i2s_params {}; // a write says no more than its lease
// A write's state, set by submit and by the driver as it moves.
struct i2s_payload {
  std::uint32_t samples = 0;     // of both sides
  std::uint32_t done = 0;        // of these, those that were played, set at its end
  std::uint32_t epoch = 0;       // the driver's epoch at submit: older ones were stopped
  bool cancel = false;           // Ops::cancel
  bool discontinuity = false;    // reported in its completion
  std::uint32_t transferred = 0; // bytes, set at its completion
};
} // namespace detail

// `Addresses` says where the chip sees memory: called with (memory, size) it gives the bus address
// of these bytes, as a 32-bit number. `Depth` writes wait at the most, the one that plays among
// them.
template <regs::bus B, class Addresses, std::size_t Depth = 4>
class i2s_transmitter {
  static_assert(Depth >= 2, "a stream without gaps needs two writes at a time");
  using queue_type = io::op_queue<detail::i2s_payload, Depth>;
  using slot = typename queue_type::slot;

public:
  // io::slot_awaiter's policy. For the awaiter only.
  struct write_ops {
    using backend_type = i2s_transmitter;
    using table_type = typename queue_type::table_type;
    using params_type = detail::i2s_params;
    using result_type = i2s::completion;
    static table_type& table(i2s_transmitter& of) noexcept { return of.queue_.table(); }
    static io::result<bool> submit(i2s_transmitter& of, slot& op, const params_type&) noexcept {
      return of.submit(op);
    }
    static void cancel(i2s_transmitter&, slot& op) noexcept { op.payload.cancel = true; }
    static result_type finish(i2s_transmitter&, slot& op) noexcept;
    static result_type fail(io::error why, vtr::lease&& buffer) noexcept;
  };

  // The open stream, an i2s::output. Destroying it stops the stream and closes the port.
  class port {
  public:
    port() noexcept = default;
    port(port&& other) noexcept : of_(std::exchange(other.of_, nullptr)) {}
    port& operator=(port&& other) noexcept {
      if (this != &other) {
        reset();
        of_ = std::exchange(other.of_, nullptr);
      }
      return *this;
    }
    port(const port&) = delete;
    port& operator=(const port&) = delete;
    ~port() { reset(); }

    io::slot_awaiter<write_ops> write(vtr::lease buffer, io::cancel_token cancel = {}) noexcept {
      return {*of_, std::move(buffer), detail::i2s_params{}, cancel};
    }
    [[nodiscard]] const i2s::stream_config& config() const noexcept { return of_->stream_; }
    [[nodiscard]] std::uint32_t frame_rate() const noexcept { return of_->clock_.frame_rate; }
    void stop() noexcept { of_->stop_stream(); }

  private:
    friend class i2s_transmitter;
    explicit port(i2s_transmitter* of) noexcept : of_(of) {}
    void reset() noexcept {
      if (i2s_transmitter* const of = std::exchange(of_, nullptr))
        of->close();
    }
    i2s_transmitter* of_ = nullptr;
  };
  using port_type = port;

  // `pio` and `copies` are the drivers of the block and of the DMA; both outlive this object, and
  // so do the leases of its writes, which it owns until their end. Nothing is written here.
  i2s_transmitter(pio::block<B>& pio, dma<B>& copies, Addresses addresses,
                  const i2s_wiring& wiring) noexcept
      : pio_(&pio), dma_(&copies), addresses_(addresses), wires_(wiring) {}
  i2s_transmitter(const i2s_transmitter&) = delete;
  i2s_transmitter& operator=(const i2s_transmitter&) = delete;

  // Opens the port and drives the three pins low. invalid_argument for what i2s::check_config
  // refuses; unsupported for what pio::i2s_clock_for does, and for more than two channels; in_use
  // when it is open, and when the state machine, the room for its program or one of the DMA
  // channels is in use by somebody else.
  [[nodiscard]] i2s::result<port> open(const i2s::stream_config& config) noexcept;

  // An io::event_source: completes what has ended, and keeps the next write behind the one that
  // plays. A write must be followed by a call of it, and so must each of the two interrupts.
  bool poll() noexcept;

  // The gaps that somebody heard since this object was made: writes that came after the end of
  // the one before, and samples that did not come in time out of a lease's memory.
  [[nodiscard]] std::uint32_t gaps() const noexcept { return gaps_; }
  // Writes that ended with `fault`.
  [[nodiscard]] std::uint32_t faults() const noexcept { return faults_; }
  [[nodiscard]] std::size_t in_flight() const noexcept { return queue_.in_flight(); }

private:
  // A write that is in the hands of the DMA, or its loader's.
  struct taken {
    slot* op = nullptr; // null: none
    io::op_id id{};
    std::uint32_t address = 0; // of its first sample, on the chip's bus
    std::uint32_t samples = 0; // that the player copies: fewer than its own after a cancel
    bool cut = false;          // a cancel was carried out
    // While it is starved: how many samples it had then, and the frames of zeros since.
    std::uint32_t starved_at = ~std::uint32_t{0}, zeros = 0;
  };
  enum class progress : std::uint8_t { none, moved, completed };

  io::result<bool> submit(slot& op) noexcept;
  bool finish_stopped() noexcept;
  progress step() noexcept;
  progress step_end() noexcept;
  progress starved() noexcept;
  progress advance() noexcept;
  progress follow() noexcept;
  progress cut() noexcept;
  progress drop_armed() noexcept;
  progress fail() noexcept;
  void begin(taken next) noexcept;
  void arm_next() noexcept;
  taken take_next() noexcept;
  void complete(const taken& ended, i2s::error why) noexcept;
  void mark_gap() noexcept;

  [[nodiscard]] bool loader_ran() noexcept;
  [[nodiscard]] bool player_runs() noexcept {
    return dma_->state(wires_.player) == dma_state::running;
  }
  [[nodiscard]] bool halted() noexcept {
    return dma_->state(wires_.player) == dma_state::error ||
           dma_->state(wires_.loader) == dma_state::error;
  }
  [[nodiscard]] std::uint32_t copied(const taken& of) noexcept;
  bool copy(std::uint32_t address, std::uint32_t samples) noexcept;
  void halt_copies() noexcept;
  bool whole_frames() noexcept;

  bool configure() noexcept;
  void start_clocks() noexcept;
  void silence() noexcept;
  void stop_stream() noexcept;
  void close() noexcept;
  bool take_dry() noexcept;
  void watch_for_dry(bool on) noexcept;
  [[nodiscard]] std::uint8_t flag() const noexcept {
    return static_cast<std::uint8_t>(1u << wires_.state_machine);
  }
  [[nodiscard]] std::uint32_t sample_size() const noexcept {
    return i2s::sample_bytes(stream_.sample_bits);
  }

  pio::block<B>* pio_;
  dma<B>* dma_;
  [[no_unique_address]] Addresses addresses_;
  i2s_wiring wires_;
  i2s::stream_config stream_{};
  pio::i2s_clock clock_{};

  queue_type queue_; // the writes that the DMA does not know of yet
  taken playing_{};  // the player has it, or its last frames are in the FIFO
  taken armed_{};    // the loader has it, for the end of `playing_`
  // What the loader copies into the player's count and address: a write, and then nothing. The
  // chip reads it, so it is written only while the loader is disarmed.
  alignas(8) std::array<std::uint32_t, 4> block_{};

  std::uint32_t epoch_ = 0; // counts stop(): a write of an earlier epoch completes `stopped`
  std::uint32_t gaps_ = 0, faults_ = 0;
  bool open_ = false;
  bool running_ = false;     // the state machine, and with it the clocks
  bool dry_ = false;         // the last write has been played, and zeros are
  bool after_fault_ = false; // the next start follows a fault: the listener heard a gap
  bool broken_ = false;      // the DMA did not do what it was told: fail() is next
  bool watching_ = false;    // the PIO's interrupt is on
};

} // namespace vtr::rp2350

#include <vtr/rp2350/detail/i2s_impl.hpp> // IWYU pragma: export

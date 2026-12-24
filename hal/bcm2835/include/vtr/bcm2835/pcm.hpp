// The BCM2835 PCM block (`brcm,bcm2835-i2s`, 0x7e203000) as decision 0088's I²S controller:
// one port of one or two channels of 8 to 32 bits, in all five formats, driving the bit and
// frame clocks or taking them, its FIFOs serviced by poll(). Written from the BCM2835 ARM
// Peripherals manual, chapter 8 (registers: pcm_regs); the block's own bit clock is the
// clock manager's PCM generator (cprman.hpp, clocks::pcm).
//
//   pcm_layout(config)      MODE_A and the channel positions for a stream (pcm_format.hpp)
//   pcm_config, pcm_stats   the controller's options and what it counted
//   pcm_controller<B, C>    the controller: open(config), poll(), next_due()
//
// Service. There is no interrupt and no DMA: poll() must run at next_due(), and at most
// service_slack() later, or the stream has a gap (reported, never hidden). The FIFOs hold 64
// words, a word being a frame of two 16-bit samples or one sample of any other stream, and
// poll() is due every 16. The slack is the time the other 48 last, less a frame:
//                      48 kHz    96 kHz    192 kHz
//   16-bit stereo      979 us    489 us    244 us
//   wider, stereo      479 us    239 us    119 us
// A composition that cannot promise that needs DMA. The interrupt is not offered because
// INTEN_A and the FIFO thresholds may not be changed while the block runs (8.8), and the
// transmit interrupt is a level: it would stay asserted while a queue's last words drain.
//
// Order (8.4.1). The first operation after open(), stop() or a failure sets the block up: the
// generator, EN and STBY, the configuration, four bit clocks for the RAMs and two for the
// FIFOs' clear, each waited for through SYNC (by poll(), not by spinning). Then TXON follows a
// preload, and RXON the first read. While the block runs only those bits are written, and the
// two error flags, to clear them; 8.8 says that only EN, TXON and RXON may be, 8.5 that an error
// is cleared by writing it, so clearing one is taken to be allowed.
//
// The stream:
//   Writes  A write completes when its last frame has been played: when the FIFO ran dry
//           after it, or when enough words follow it that it must have left the FIFO (so a
//           write followed by less than a FIFO's worth completes with what follows it).
//           To play without a gap keep more than a FIFO of frames queued behind a write.
//   Reads   Frames that arrive a frame time or more after a read ended, with no other queued,
//           are dropped, and the next read has `discontinuity`.
//   Gaps    The block plays zeros while the FIFO is empty, and drops what arrives when it is
//           full, a sample at a time: with two words a frame the channels could change places
//           (8.5). TXSYNC and RXSYNC say so. The driver looks for a gap at every word it puts
//           in, and then pads or skips one word if TXSYNC asks for it; on the other side it
//           empties the receive FIFO and drops one word if RXSYNC asks. At most three frames
//           around a gap are broken. A gap inside an operation is reported in that
//           operation's completion; a write after the FIFO had run dry begins with a silent
//           frame.
//
// What is owned, and until when:
//   the generator  the constructor refuses one that runs. It runs from the first operation to
//                  stop(), a failure or the port's end (not at all in the target role).
//   a buffer       from its submission to its completion. Its bytes are copied to and from
//                  the FIFO by poll(); the hardware never has its address.
//   the clocks     run on between operations, playing silence, until stop() or the port ends.
//
// Failures: timeout when the bit clock does not come (SYNC, or a direction that makes no
// progress in the time of a FIFO plus `slack`), fault when the generator does not stop to be
// set. Either stops the whole block, because its FIFOs cannot be cleared one at a time while
// the other runs: the operations under way in both directions complete with it, those behind
// them start the stream afresh with `discontinuity`.
//
// To verify on hardware: the FIFO depth (64 words is an inference from the 7-bit request
// levels; a preload that fills the FIFO measures it), the clearing of the error flags while
// the block runs, and the reading of TXSYNC and RXSYNC (a clear flag: the next word belongs
// to the second channel).
//
// Errors: the constructor throws. The i2s concepts' operations are noexcept and give
// i2s::error values. Not offered: more than two channels, PDM and gray-code input.
// Context: one core, tasks only.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vtr/bcm2835/cprman.hpp>
#include <vtr/bcm2835/error.hpp>
#include <vtr/bcm2835/gpclk.hpp>
#include <vtr/bcm2835/pcm_format.hpp>
#include <vtr/i2s/i2s.hpp>
#include <vtr/io/op_queue.hpp>
#include <vtr/io/slot_awaiter.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/time/time.hpp>

namespace vtr::bcm2835 {

inline constexpr std::uint32_t pcm_fifo_words = 64; // see "To verify on hardware"
inline constexpr std::uint32_t pcm_service_words = 16;

// A controller's configuration; copied in.
struct pcm_config {
  // The bit clock's source and MASH in the controller role. PLLD with one MASH stage reaches
  // every audio rate; its jitter is one period of PLLD (2 ns).
  clock_source source = clock_source::plld;
  std::uint8_t mash = 1;
  std::uint32_t rate_tolerance_ppm = 500;        // a frame rate missed by more is unsupported
  time::duration slack = time::milliseconds(10); // added to every bound; not negative

  // A MASH the generator has, and no negative slack. The constructor refuses the rest.
  [[nodiscard]] constexpr bool valid() const noexcept {
    return mash <= 3 && slack >= time::duration::zero();
  }
};

// What the controller counted since it was built.
struct pcm_stats {
  std::uint64_t underruns = 0; // gaps in what was played with a write to follow
  std::uint64_t overruns = 0;  // gaps in what was captured
  std::uint64_t timeouts = 0;  // the bit clock did not come
  std::uint64_t faults = 0;    // the generator did not stop
};

namespace detail {
struct pcm_params {
  std::uint32_t frames = 0; // a read's; 0 for a write
};
// A queued operation's state, set by submit and by the driver as it moves.
struct pcm_payload {
  std::uint32_t words = 0;       // FIFO words the operation takes
  std::uint32_t done = 0;        // words moved so far
  std::uint32_t epoch = 0;       // the controller's epoch at submit: older ones were stopped
  bool cancel = false;           // Ops::cancel
  bool discontinuity = false;    // reported in its completion
  std::uint32_t transferred = 0; // bytes, set at its completion
};
} // namespace detail

// The PCM block as an i2s::controller (see the header comment). Neither copied nor moved.
// `clocks` and `clock` must outlive it; it must outlive its port and every operation.
template <regs::bus B, time::clock Clock, std::size_t Depth = 8>
class pcm_controller {
  static_assert(Depth >= 2);
  using queue_type = io::op_queue<detail::pcm_payload, Depth>;
  using slot = typename queue_type::slot;

public:
  // io::slot_awaiter's policies, one queue for each direction. For the awaiter only.
  template <bool Read>
  struct stream_ops {
    using backend_type = pcm_controller;
    using table_type = typename queue_type::table_type;
    using params_type = detail::pcm_params;
    using result_type = i2s::completion;
    static table_type& table(pcm_controller& pcm) noexcept {
      return Read ? pcm.rx_q_.table() : pcm.tx_q_.table();
    }
    static io::result<bool> submit(pcm_controller& pcm, slot& op,
                                   const params_type& params) noexcept {
      return pcm.submit(Read, op, params);
    }
    static void cancel(pcm_controller&, slot& op) noexcept { op.payload.cancel = true; }
    static result_type finish(pcm_controller&, slot& op) noexcept;
    static result_type fail(io::error why, vtr::lease&& buffer) noexcept;
  };
  using write_ops = stream_ops<false>;
  using read_ops = stream_ops<true>;

  // The open stream (i2s::port). Destroying it stops the stream and closes the port.
  class port {
  public:
    port() noexcept = default;
    port(port&& other) noexcept : pcm_(std::exchange(other.pcm_, nullptr)) {}
    port& operator=(port&& other) noexcept {
      if (this != &other) {
        reset();
        pcm_ = std::exchange(other.pcm_, nullptr);
      }
      return *this;
    }
    port(const port&) = delete;
    port& operator=(const port&) = delete;
    ~port() { reset(); }

    io::slot_awaiter<write_ops> write(vtr::lease buffer, io::cancel_token cancel = {}) noexcept {
      return {*pcm_, std::move(buffer), detail::pcm_params{0}, cancel};
    }
    io::slot_awaiter<read_ops> read(vtr::lease buffer, std::uint32_t frames,
                                    io::cancel_token cancel = {}) noexcept {
      return {*pcm_, std::move(buffer), detail::pcm_params{frames}, cancel};
    }
    [[nodiscard]] const i2s::stream_config& config() const noexcept { return pcm_->stream_; }
    [[nodiscard]] std::uint32_t frame_rate() const noexcept { return pcm_->rate_; }
    void stop() noexcept { pcm_->stop_stream(); }

  private:
    friend class pcm_controller;
    explicit port(pcm_controller* pcm) noexcept : pcm_(pcm) {}
    void reset() noexcept {
      if (pcm_ != nullptr) {
        pcm_->stop_stream();
        pcm_->open_ = false;
      }
      pcm_ = nullptr;
    }
    pcm_controller* pcm_ = nullptr;
  };
  using port_type = port;

  // Disables the block. Throws: `invalid_argument` (`bad_config`) for a negative slack or a
  // MASH past 3; `state_conflict` (`in_use`) when the PCM generator runs already.
  pcm_controller(B bus, cprman<B>& clocks, Clock& clock, const pcm_config& config = {});
  pcm_controller(const pcm_controller&) = delete;
  pcm_controller& operator=(const pcm_controller&) = delete;
  ~pcm_controller() { halt(); }

  // Opens the port. invalid_argument for what i2s::check_config refuses; unsupported for
  // more than two channels and, in the controller role, a frame rate the generator misses by
  // more than rate_tolerance_ppm (its source is off, or no divisor comes near); in_use when
  // open. Writes nothing.
  [[nodiscard]] i2s::result<port> open(const i2s::stream_config& cfg) noexcept;

  // --- io::event_source -------------------------------------------------------------------
  // True if it completed an operation.
  bool poll() noexcept;
  // When poll() must run again (instant::max() when no operation waits).
  [[nodiscard]] time::instant next_due() const noexcept;

  // --- observation --------------------------------------------------------------------------
  // How long after next_due() poll() may run with no gap in the open stream.
  [[nodiscard]] time::duration service_slack() const noexcept {
    return frames_time((pcm_fifo_words - pcm_service_words) / layout_.frame_words - 1);
  }
  // The duration of `frames` frames at the stream's rate (rounded up to a nanosecond).
  [[nodiscard]] time::duration frames_time(std::uint64_t frames) const noexcept {
    return bits_time(frames * layout_.frame_bits);
  }
  [[nodiscard]] std::size_t in_flight() const noexcept {
    return tx_q_.in_flight() + rx_q_.in_flight();
  }
  // The FIFO's depth: pcm_fifo_words until a preload has filled and so measured it.
  [[nodiscard]] std::uint32_t fifo_words() const noexcept { return fifo_words_; }
  [[nodiscard]] const pcm_stats& stats() const noexcept { return stats_; }

private:
  // What the block is doing: off, or set up as far as the SYNC echo waited for, or running
  // (TXON or RXON may be set).
  enum class stage : std::uint8_t { off, waking, awake, clearing, running };
  // A write that has words in the FIFO. `end` is the stream's word count after its last word
  // so far; `cut` when a cancel stopped it there.
  struct tx_entry {
    io::op_id id{};
    std::uint64_t end = 0;
    bool cut = false;
  };

  std::uint32_t rd(std::uint32_t off) noexcept { return bus_.template read<std::uint32_t>(off); }
  void wr(std::uint32_t off, std::uint32_t value) noexcept {
    bus_.template write<std::uint32_t>(off, value);
  }
  [[nodiscard]] time::duration bits_time(std::uint64_t bits) const noexcept {
    return time::nanoseconds(
        static_cast<std::int64_t>((bits * 1'000'000'000u + bit_hz_ - 1) / bit_hz_));
  }
  [[nodiscard]] time::duration words_time(std::uint32_t words) const noexcept {
    return frames_time((words + layout_.frame_words - 1) / layout_.frame_words);
  }
  // How long a direction may go without progress.
  [[nodiscard]] time::duration bound() const noexcept {
    return words_time(fifo_words_) + frames_time(2) + config_.slack;
  }
  [[nodiscard]] bool tx_on() const noexcept { return (cs_ & pcm_regs::cs_txon) != 0; }
  [[nodiscard]] bool rx_on() const noexcept { return (cs_ & pcm_regs::cs_rxon) != 0; }
  [[nodiscard]] slot* tx_slot(const tx_entry& entry) noexcept {
    return tx_q_.table().lookup(entry.id);
  }
  [[nodiscard]] tx_entry& tx_back() noexcept {
    return ring_[(ring_head_ + ring_count_ - 1) % Depth];
  }
  [[nodiscard]] bool tx_more() noexcept;
  [[nodiscard]] std::uint32_t played_bytes(const tx_entry& entry) noexcept;

  io::result<bool> submit(bool read, slot& op, const detail::pcm_params& params) noexcept;
  bool finish_stopped() noexcept;

  // Setting up and stopping.
  bool begin(time::instant now) noexcept;
  bool settle(time::instant now) noexcept;
  void flip_sync(std::uint32_t with, time::instant now) noexcept;
  void halt() noexcept;
  void stop_stream() noexcept;
  bool fail_all(i2s::error why) noexcept;

  // Writes.
  bool step_tx(time::instant now) noexcept;
  void observe_tx(time::instant now) noexcept;
  void schedule_tx(time::instant now) noexcept;
  [[nodiscard]] std::uint32_t word_of(const slot& op) const noexcept;
  bool begin_write() noexcept;
  void push(time::instant now) noexcept;
  void ran_dry(slot& op, bool& gap) noexcept;
  bool align_tx(detail::pcm_payload& p, std::uint32_t status) noexcept;
  void note_gap(slot& op) noexcept;
  bool complete_front() noexcept;

  // Reads.
  bool step_rx(time::instant now) noexcept;
  bool begin_read(time::instant now) noexcept;
  void drain_rx() noexcept;
  void take_words() noexcept;
  // The whole frames a read holds, in bytes of the stream that is open now.
  [[nodiscard]] std::uint32_t filled_bytes(const detail::pcm_payload& p) const noexcept {
    return p.done / layout_.frame_words * i2s::frame_bytes(stream_);
  }
  bool complete_rx(i2s::error why) noexcept;

  B bus_;
  cprman<B>* clocks_;
  Clock* clock_;
  pcm_config config_;

  // The open stream: its configuration, registers, bit clock and frame rate.
  bool open_ = false;
  i2s::stream_config stream_{};
  pcm_format layout_{};
  std::uint64_t bit_hz_ = 1;
  std::uint32_t rate_ = 0;
  std::uint32_t fifo_words_ = pcm_fifo_words;

  // The block: CS_A as written (without the bits that clear), and the wait for SYNC.
  stage stage_ = stage::off;
  std::uint32_t cs_ = 0;
  time::instant settle_poll_{}, settle_deadline_{};
  // stop() counts epochs: an operation submitted before the last stop() completes stopped.
  // stop_pending_ is set by stop() until poll() has completed them.
  std::uint32_t epoch_ = 0;
  bool stop_pending_ = false;

  // Writes: those not yet in the FIFO, those in it (a ring, oldest first), the words pushed
  // since TXON and those known to have been played.
  queue_type tx_q_;
  std::array<tx_entry, Depth> ring_{};
  std::size_t ring_head_ = 0, ring_count_ = 0;
  std::uint64_t pushed_ = 0, played_ = 0;
  bool tx_dry_ = false;       // the FIFO ran dry, and nothing has been pushed since
  bool tx_unaligned_ = false; // it did: compare the channels before the next word
  bool tx_gap_ = false;       // the next write follows a failure: discontinuity
  time::instant tx_end_{};    // when what is in the FIFO has been played, to within a frame
  time::instant tx_poll_{}, tx_deadline_{};

  // Reads: those queued and the one filling.
  queue_type rx_q_;
  slot* active_ = nullptr;
  io::op_id active_id_{};
  bool rx_skip_ = false;    // the next word is a second channel's whose first was lost
  bool rx_gap_ = false;     // the next read follows a failure: discontinuity
  time::instant rx_idle_{}; // when the last read ended
  time::instant rx_poll_{}, rx_deadline_{};

  pcm_stats stats_{};
};

} // namespace vtr::bcm2835

#include <vtr/bcm2835/detail/pcm_impl.hpp> // IWYU pragma: export
